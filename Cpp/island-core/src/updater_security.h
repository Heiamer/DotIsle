#pragma once
// Shared OTA transport security, host allowlist, and ECDSA P-256 manifest signature verification.
// Pure C++23 policy/parsing logic compiles cross-platform for unit tests; Windows CNG (BCrypt)
// verification is enabled under _WIN32.
#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

namespace island::updater_sec {

struct ParsedUpdateUrl {
    bool isHttps = false;
    std::wstring host; // lowercased ASCII host without trailing dot
    uint16_t port = 0;
    std::wstring path; // starts with '/'
};

struct PinnedPublicKey {
    std::string_view keyId;
    // Uncompressed NIST P-256 public key point: 32-byte big-endian X || 32-byte big-endian Y.
    // An all-zero array marks an inactive rollover slot.
    std::array<uint8_t, 64> xy{};
};

struct DetachedSignature {
    std::string keyId;
    std::array<uint8_t, 64> rawSig{}; // IEEE P1363 raw r (32B) || s (32B)
};

// Two-slot pinned public key table for seamless OTA key rotation.
// During key rollover:
//   1. Populate slot 1 ("dotisle-ota-2026-next") with the new public key and ship a release.
//   2. Switch CI secret OTA_MANIFEST_SIGNING_KEY_PEM and OTA_MANIFEST_SIGNING_KEY_ID to the new key.
//   3. In a subsequent release, promote slot 1 to slot 0 and clear slot 1.
// To derive the 64-byte X||Y hex for a PEM key:
//   python build/sign_manifest.py pubkey-hex --key-file <private-or-public.pem>
inline constexpr std::array<PinnedPublicKey, 2> kPinnedManifestKeys{{
    {
        "dotisle-ota-2026-primary",
        {
            0x80, 0x21, 0xc0, 0x0d, 0x05, 0x29, 0x17, 0x34, 0xb2, 0x58, 0x56, 0xd2, 0xdb, 0xf1, 0x0a, 0xd3,
            0x87, 0x31, 0x13, 0x8a, 0x74, 0x26, 0x53, 0x9d, 0xad, 0x92, 0x81, 0x5f, 0x17, 0x31, 0x18, 0xf0,
            0x67, 0x5a, 0x8d, 0x32, 0x7b, 0xec, 0x40, 0x4a, 0x3d, 0xcf, 0xad, 0x66, 0x2c, 0x70, 0xce, 0x0f,
            0xa7, 0x57, 0x96, 0xf2, 0x34, 0xf8, 0x3e, 0xa4, 0xfb, 0xc6, 0x05, 0xa8, 0x67, 0x1e, 0x7e, 0x04,
        },
    },
    {
        "dotisle-ota-2026-next", {}, // Inactive rollover slot until the next key rotation
    },
}};

inline constexpr std::array<std::wstring_view, 18> kAllowedProductionHosts{{
    // GitHub release API, web redirects, and official release asset CDNs
    L"github.com",
    L"api.github.com",
    L"objects.githubusercontent.com",
    L"release-assets.githubusercontent.com",
    L"github-releases.githubusercontent.com",
    // GitCode release API, web, and official release asset CDNs
    L"gitcode.com",
    L"api.gitcode.com",
    L"raw.gitcode.com",
    L"cdn-static.gitcode.com",
    L"cdn.gitcode.com",
    L"releases.gitcode.com",
    L"gitcode-release.obs.cn-north-4.myhuaweicloud.com",
    // Gitee release API, web, and official release asset CDNs
    L"gitee.com",
    L"api.gitee.com",
    L"foruda.gitee.com",
    L"cdn.gitee.com",
    L"assets.gitee.com",
    L"releases.gitee.com",
}};

inline std::wstring normalizeAsciiHost(std::wstring_view rawHost) {
    if (rawHost.empty()) return {};
    std::wstring out;
    out.reserve(rawHost.size());
    for (wchar_t ch : rawHost) {
        if (ch <= 0x20 || ch >= 0x7f) return {};
        if (ch >= L'A' && ch <= L'Z') {
            out.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        } else {
            out.push_back(ch);
        }
    }
    if (!out.empty() && out.back() == L'.') out.pop_back();
    if (out.empty()) return {};
    for (wchar_t ch : out) {
        const bool ok = (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') || ch == L'-' || ch == L'.';
        if (!ok) return {};
    }
    return out;
}

inline bool isAllowedUpdateHost(std::wstring_view rawHost, bool allowLocalTestHttp) {
    const std::wstring host = normalizeAsciiHost(rawHost);
    if (host.empty()) return false;
    if (allowLocalTestHttp && host == L"127.0.0.1") return true;
    for (const auto allowed : kAllowedProductionHosts) {
        if (host == allowed) return true;
    }
    return false;
}

inline bool parseUpdateUrlComponents(std::wstring_view url, ParsedUpdateUrl& out) {
    out = ParsedUpdateUrl{};
    if (url.empty() || url.size() > 2048) return false;
    for (wchar_t ch : url) {
        if (ch <= 0x20 || ch == 0x7f) return false;
    }

    const size_t schemeEnd = url.find(L"://");
    if (schemeEnd == std::wstring_view::npos || schemeEnd == 0) return false;

    std::wstring scheme;
    scheme.reserve(schemeEnd);
    for (size_t i = 0; i < schemeEnd; ++i) {
        wchar_t ch = url[i];
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
        scheme.push_back(ch);
    }

    if (scheme == L"https") {
        out.isHttps = true;
        out.port = 443;
    } else if (scheme == L"http") {
        out.isHttps = false;
        out.port = 80;
    } else {
        return false;
    }

    const std::wstring_view rest = url.substr(schemeEnd + 3);
    if (rest.empty()) return false;

    const size_t pathPos = rest.find_first_of(L"/?#");
    const std::wstring_view authority = (pathPos == std::wstring_view::npos) ? rest : rest.substr(0, pathPos);
    if (authority.empty()) return false;

    // Reject userinfo ('@') and backslashes in authority to prevent parser differentials.
    if (authority.contains(L'@') || authority.contains(L'\\')) {
        return false;
    }

    std::wstring_view hostPart = authority;
    const size_t colonPos = authority.find(L':');
    if (colonPos != std::wstring_view::npos) {
        if (colonPos + 1 <= authority.size() && std::wstring_view(authority).substr(colonPos + 1).contains(L':'))
            return false;
        hostPart = authority.substr(0, colonPos);
        const std::wstring_view portPart = authority.substr(colonPos + 1);
        if (portPart.empty() || portPart.size() > 5) return false;
        uint32_t portNum = 0;
        for (wchar_t ch : portPart) {
            if (ch < L'0' || ch > L'9') return false;
            portNum = portNum * 10u + static_cast<uint32_t>(ch - L'0');
        }
        if (portNum == 0 || portNum > 65535u) return false;
        out.port = static_cast<uint16_t>(portNum);
    }

    out.host = normalizeAsciiHost(hostPart);
    if (out.host.empty()) return false;

    if (pathPos == std::wstring_view::npos) {
        out.path = L"/";
    } else {
        std::wstring_view rawPath = rest.substr(pathPos);
        const size_t fragPos = rawPath.find(L'#');
        if (fragPos != std::wstring_view::npos) rawPath = rawPath.substr(0, fragPos);
        if (rawPath.empty() || rawPath.front() != L'/') {
            out.path = L"/" + std::wstring(rawPath);
        } else {
            out.path = std::wstring(rawPath);
        }
    }
    return true;
}

inline bool isAllowedUpdateUrl(std::wstring_view url, bool allowLocalTestHttp, ParsedUpdateUrl* parsedOut = nullptr) {
    ParsedUpdateUrl parsed;
    if (!parseUpdateUrlComponents(url, parsed)) return false;
    if (!parsed.isHttps) {
        if (!allowLocalTestHttp || parsed.host != L"127.0.0.1") return false;
    } else {
        if (!isAllowedUpdateHost(parsed.host, allowLocalTestHttp)) return false;
    }
    if (parsedOut) *parsedOut = std::move(parsed);
    return true;
}

inline bool isAllowedRedirect(std::wstring_view initialUrl, std::wstring_view finalUrl, bool allowLocalTestHttp) {
    ParsedUpdateUrl initialParsed;
    ParsedUpdateUrl finalParsed;
    if (!parseUpdateUrlComponents(initialUrl, initialParsed)) return false;
    if (!isAllowedUpdateUrl(finalUrl, allowLocalTestHttp, &finalParsed)) return false;
    // Never permit HTTPS-to-HTTP downgrade, even in local test mode.
    if (initialParsed.isHttps && !finalParsed.isHttps) return false;
    return true;
}

inline bool isHexChar(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

inline int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

inline bool decodeHexBytes(std::string_view hex, std::vector<uint8_t>& out) {
    out.clear();
    if (hex.empty() || (hex.size() % 2) != 0) return false;
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int hi = hexValue(hex[i]);
        const int lo = hexValue(hex[i + 1]);
        if (hi < 0 || lo < 0) {
            out.clear();
            return false;
        }
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return true;
}

inline bool decodeBase64Strict(std::string_view input, std::vector<uint8_t>& out) {
    out.clear();
    if (input.empty() || (input.size() % 4) != 0) return false;
    auto b64Val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    out.reserve((input.size() / 4) * 3);
    for (size_t i = 0; i < input.size(); i += 4) {
        const char c0 = input[i];
        const char c1 = input[i + 1];
        const char c2 = input[i + 2];
        const char c3 = input[i + 3];
        const int v0 = b64Val(c0);
        const int v1 = b64Val(c1);
        if (v0 < 0 || v1 < 0) {
            out.clear();
            return false;
        }

        const bool p2 = (c2 == '=');
        const bool p3 = (c3 == '=');
        if (p2 && !p3) {
            out.clear();
            return false;
        }
        if ((p2 || p3) && i + 4 != input.size()) {
            out.clear();
            return false;
        }

        const int v2 = p2 ? 0 : b64Val(c2);
        const int v3 = p3 ? 0 : b64Val(c3);
        if (v2 < 0 || v3 < 0) {
            out.clear();
            return false;
        }

        if (p2 && (v1 & 0x0F) != 0) {
            out.clear();
            return false;
        }
        if (!p2 && p3 && (v2 & 0x03) != 0) {
            out.clear();
            return false;
        }

        out.push_back(static_cast<uint8_t>((v0 << 2) | (v1 >> 4)));
        if (!p2) out.push_back(static_cast<uint8_t>(((v1 & 0x0F) << 4) | (v2 >> 2)));
        if (!p3) out.push_back(static_cast<uint8_t>(((v2 & 0x03) << 6) | v3));
    }
    return true;
}

inline std::string_view trimAscii(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

inline bool parseDetachedSignature(std::string_view text, DetachedSignature& out) {
    out = DetachedSignature{};
    if (text.empty() || text.size() > 4096) return false;
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }

    std::istringstream iss{std::string(text)};
    std::string line;
    bool sawHeader = false;
    std::string alg;
    std::string keyId;
    std::string sigB64;

    while (std::getline(iss, line)) {
        const std::string_view trimmed = trimAscii(line);
        if (trimmed.empty()) continue;
        if (!sawHeader) {
            if (trimmed != "dotisle-sig-v1") return false;
            sawHeader = true;
            continue;
        }
        const size_t eq = trimmed.find('=');
        if (eq == std::string_view::npos || eq == 0) return false;
        const std::string_view k = trimAscii(trimmed.substr(0, eq));
        const std::string_view v = trimAscii(trimmed.substr(eq + 1));
        if (k == "alg")
            alg = std::string(v);
        else if (k == "key")
            keyId = std::string(v);
        else if (k == "sig")
            sigB64 = std::string(v);
        else
            return false;
    }

    if (!sawHeader || alg != "ecdsa-p256-sha256" || keyId.empty() || sigB64.empty()) return false;
    std::vector<uint8_t> decoded;
    if (!decodeBase64Strict(sigB64, decoded) || decoded.size() != 64) return false;

    out.keyId = std::move(keyId);
    std::copy_n(decoded.begin(), 64, out.rawSig.begin());
    return true;
}

inline bool isPinnedKeyActive(const PinnedPublicKey& key) {
    for (uint8_t b : key.xy) {
        if (b != 0) return true;
    }
    return false;
}

inline std::vector<PinnedPublicKey> selectVerificationKeys(std::string_view keyIdHint,
                                                           const std::array<PinnedPublicKey, 2>& pinned,
                                                           std::string_view testPubKeyHex = {}) {
    std::vector<PinnedPublicKey> selected;
    const std::string_view trimmedTest = trimAscii(testPubKeyHex);
    if (!trimmedTest.empty()) {
        std::vector<uint8_t> bytes;
        if (!decodeHexBytes(trimmedTest, bytes) || bytes.size() != 64) return {};
        PinnedPublicKey testKey{};
        testKey.keyId = "dotisle-test-key";
        std::copy_n(bytes.begin(), 64, testKey.xy.begin());
        if (!isPinnedKeyActive(testKey)) return {};
        selected.push_back(testKey);
        return selected;
    }

    // Prioritize matching keyId first, then include any other active rollover slot.
    for (const auto& k : pinned) {
        if (isPinnedKeyActive(k) && k.keyId == keyIdHint) selected.push_back(k);
    }
    for (const auto& k : pinned) {
        if (isPinnedKeyActive(k) && k.keyId != keyIdHint) selected.push_back(k);
    }
    return selected;
}

inline std::string extractShaForAssetUtf8(std::string_view manifest, std::string_view assetName) {
    if (manifest.empty() || assetName.empty()) return {};
    std::istringstream iss{std::string(manifest)};
    std::string line;
    while (std::getline(iss, line)) {
        if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        std::istringstream ls(line);
        std::string hash;
        std::string name;
        if (ls >> hash >> name) {
            if (!name.empty() && name[0] == '*') name.erase(0, 1);
            if (name == assetName && hash.size() == 64 &&
                std::all_of(hash.begin(), hash.end(), [](char c) { return isHexChar(c); })) {
                std::transform(hash.begin(), hash.end(), hash.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return hash;
            }
        }
    }
    return {};
}

inline std::wstring asciiToWide(std::string_view ascii) {
    std::wstring out;
    out.reserve(ascii.size());
    for (char c : ascii)
        out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
    return out;
}

inline std::string wideToAscii(std::wstring_view wide) {
    std::string out;
    out.reserve(wide.size());
    for (wchar_t ch : wide) {
        if (ch > 0x7f) return {};
        out.push_back(static_cast<char>(ch));
    }
    return out;
}

#if defined(DOTISLE_ENABLE_TEST_HOOKS) && DOTISLE_ENABLE_TEST_HOOKS
inline constexpr bool kTestHooksEnabled = true;
#else
inline constexpr bool kTestHooksEnabled = false;
#endif

struct TestUpdateOverrides {
    std::wstring endpoint;
    std::string publicKeyHex;
    bool allowLocalTestHttp = false;
};

// Resolves OTA test overrides (loopback HTTP endpoint and test public key hex).
// In production builds (DOTISLE_ENABLE_TEST_HOOKS undefined / 0), hooksEnabled defaults to false
// and all overrides are unconditionally ignored.
inline TestUpdateOverrides resolveTestUpdateOverrides(bool testPipeActive, std::wstring_view envEndpoint,
                                                      std::wstring_view envPubKeyHex,
                                                      bool hooksEnabled = kTestHooksEnabled) {
    TestUpdateOverrides out{};
    if (!hooksEnabled || !testPipeActive) return out;
    if (!envEndpoint.empty() && envEndpoint.starts_with(L"http://127.0.0.1:") &&
        isAllowedUpdateUrl(envEndpoint, true)) {
        out.endpoint = std::wstring(envEndpoint);
        out.allowLocalTestHttp = true;
    }
    if (!envPubKeyHex.empty()) {
        out.publicKeyHex = wideToAscii(envPubKeyHex);
    }
    return out;
}

// Reads LYRICISLAND_TEST_PIPE, DOTISLE_TEST_UPDATE_ENDPOINT, and DOTISLE_TEST_UPDATE_PUBKEY from the
// process environment and applies the compile-time DOTISLE_ENABLE_TEST_HOOKS gate.
inline TestUpdateOverrides resolveTestUpdateOverridesFromEnv() {
#if defined(DOTISLE_ENABLE_TEST_HOOKS) && DOTISLE_ENABLE_TEST_HOOKS
#ifdef _WIN32
    auto readEnvW = [](const wchar_t* name) -> std::wstring {
        wchar_t buf[512]{};
        const DWORD len = GetEnvironmentVariableW(name, buf, ARRAYSIZE(buf));
        if (len == 0 || len >= ARRAYSIZE(buf)) return {};
        return std::wstring(buf, len);
    };
    const std::wstring pipeName = readEnvW(L"LYRICISLAND_TEST_PIPE");
    if (!pipeName.starts_with(L"LyricIsland.Settings.test.")) return {};
    return resolveTestUpdateOverrides(true, readEnvW(L"DOTISLE_TEST_UPDATE_ENDPOINT"),
                                      readEnvW(L"DOTISLE_TEST_UPDATE_PUBKEY"), true);
#else
    auto readEnvW = [](const char* name) -> std::wstring {
        const char* val = std::getenv(name);
        if (!val || *val == '\0') return {};
        return asciiToWide(val);
    };
    const std::wstring pipeName = readEnvW("LYRICISLAND_TEST_PIPE");
    if (!pipeName.starts_with(L"LyricIsland.Settings.test.")) return {};
    return resolveTestUpdateOverrides(true, readEnvW("DOTISLE_TEST_UPDATE_ENDPOINT"),
                                      readEnvW("DOTISLE_TEST_UPDATE_PUBKEY"), true);
#endif
#else
    return {};
#endif
}

#ifdef _WIN32

inline void logRejectedUpdateUrl(std::wstring_view reason, std::wstring_view url) {
    std::wstring msg = L"[DotIsle.Updater] Rejected URL (";
    msg.append(reason);
    msg.append(L"): ");
    msg.append(url);
    msg.append(L"\r\n");
    OutputDebugStringW(msg.c_str());
}

inline bool verifyEcdsaP256Sha256Raw(std::string_view message, const std::array<uint8_t, 64>& rawSig,
                                     const std::array<uint8_t, 64>& pubKeyXY) {
    // 1. Compute SHA-256 digest of message bytes.
    BCRYPT_ALG_HANDLE hashAlg = nullptr;
    BCRYPT_HASH_HANDLE hashHandle = nullptr;
    std::array<BYTE, 32> digest{};
    bool hashed = false;
    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hashAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
        if (BCRYPT_SUCCESS(BCryptCreateHash(hashAlg, &hashHandle, nullptr, 0, nullptr, 0, 0))) {
            const NTSTATUS hStatus =
                message.empty()
                    ? 0
                    : BCryptHashData(hashHandle, reinterpret_cast<PUCHAR>(const_cast<char*>(message.data())),
                                     static_cast<ULONG>(message.size()), 0);
            if (BCRYPT_SUCCESS(hStatus)) {
                hashed =
                    BCRYPT_SUCCESS(BCryptFinishHash(hashHandle, digest.data(), static_cast<ULONG>(digest.size()), 0));
            }
            BCryptDestroyHash(hashHandle);
        }
        BCryptCloseAlgorithmProvider(hashAlg, 0);
    }
    if (!hashed) return false;

    // 2. Import uncompressed P-256 public key into CNG and verify IEEE P1363 signature (r || s).
    std::array<BYTE, sizeof(BCRYPT_ECCKEY_BLOB) + 64> keyBlob{};
    auto* hdr = reinterpret_cast<BCRYPT_ECCKEY_BLOB*>(keyBlob.data());
    hdr->dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    hdr->cbKey = 32;
    std::copy_n(pubKeyXY.begin(), 64, keyBlob.begin() + sizeof(BCRYPT_ECCKEY_BLOB));

    BCRYPT_ALG_HANDLE sigAlg = nullptr;
    BCRYPT_KEY_HANDLE keyHandle = nullptr;
    bool verified = false;
    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&sigAlg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0))) {
        if (BCRYPT_SUCCESS(BCryptImportKeyPair(sigAlg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &keyHandle, keyBlob.data(),
                                               static_cast<ULONG>(keyBlob.size()), 0))) {
            std::array<BYTE, 64> sigCopy{};
            std::copy_n(rawSig.begin(), 64, sigCopy.begin());
            verified = BCRYPT_SUCCESS(BCryptVerifySignature(keyHandle, nullptr, digest.data(),
                                                            static_cast<ULONG>(digest.size()), sigCopy.data(),
                                                            static_cast<ULONG>(sigCopy.size()), 0));
            BCryptDestroyKey(keyHandle);
        }
        BCryptCloseAlgorithmProvider(sigAlg, 0);
    }
    return verified;
}

inline bool verifyManifestSignature(std::string_view manifest, std::string_view sigText,
                                    std::string_view testPubKeyHex = {},
                                    const std::array<PinnedPublicKey, 2>& pinned = kPinnedManifestKeys) {
    DetachedSignature sig;
    if (!parseDetachedSignature(sigText, sig)) return false;
    const auto keys = selectVerificationKeys(sig.keyId, pinned, testPubKeyHex);
    if (keys.empty()) return false;
    for (const auto& key : keys) {
        if (verifyEcdsaP256Sha256Raw(manifest, sig.rawSig, key.xy)) return true;
    }
    return false;
}

#endif // _WIN32

} // namespace island::updater_sec

namespace island {

inline constexpr std::size_t kMaxVersionTagLength = 32;

inline bool isAsciiDigit(wchar_t ch) noexcept {
    return ch >= L'0' && ch <= L'9';
}

inline bool isAsciiAlphaNum(wchar_t ch) noexcept {
    return (ch >= L'0' && ch <= L'9') || (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
}

// Strict semantic version allowlist shared by UpdaterService and DotIsle.Updater:
// - non-empty and <= 32 characters
// - matches ^\d+\.\d+\.\d+(-[A-Za-z0-9.]+)?$
// - prerelease label cannot start or end with '.' or contain consecutive '..'
inline bool isValidVersionTag(std::wstring_view tag) noexcept {
    if (tag.empty() || tag.size() > kMaxVersionTagLength) return false;

    std::size_t pos = 0;
    for (int part = 0; part < 3; ++part) {
        if (part > 0) {
            if (pos >= tag.size() || tag[pos] != L'.') return false;
            ++pos;
        }
        const std::size_t start = pos;
        while (pos < tag.size() && isAsciiDigit(tag[pos]))
            ++pos;
        if (pos == start) return false;
    }

    if (pos == tag.size()) return true;
    if (tag[pos] != L'-') return false;
    ++pos;

    if (pos >= tag.size()) return false;
    if (tag[pos] == L'.' || tag.back() == L'.') return false;

    wchar_t prev = L'\0';
    for (; pos < tag.size(); ++pos) {
        const wchar_t ch = tag[pos];
        if (ch == L'.') {
            if (prev == L'.') return false;
        } else if (!isAsciiAlphaNum(ch)) {
            return false;
        }
        prev = ch;
    }
    return true;
}

inline std::filesystem::path stripTrailingSeparator(std::filesystem::path p) {
    p = p.lexically_normal();
    while (p.has_relative_path() && p.filename().empty()) {
        p = p.parent_path();
    }
    return p;
}

// Verifies that candidate remains a direct child of baseDir after lexical normalization.
inline bool isDirectChildPath(const std::filesystem::path& baseDir, const std::filesystem::path& candidate) {
    if (baseDir.empty() || candidate.empty()) return false;
    const auto normBase = stripTrailingSeparator(baseDir);
    const auto normCand = stripTrailingSeparator(candidate);
    if (normBase.empty() || normCand.empty() || normCand == normBase) return false;

    const std::wstring name = normCand.filename().wstring();
    if (name.empty() || name == L"." || name == L".." || name.find_first_of(L"/\\:") != std::wstring::npos) {
        return false;
    }

    const auto parent = stripTrailingSeparator(normCand.parent_path());
    return parent == normBase;
}

// Quotes a single argument following Windows CommandLineToArgvW escaping rules:
// - doubles backslashes immediately preceding a double quote, and escapes the quote
// - doubles trailing backslashes before the closing quote
inline std::wstring quoteWindowsArg(std::wstring_view arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\r\n\v\"") == std::wstring_view::npos) {
        return std::wstring(arg);
    }

    std::wstring out;
    out.reserve(arg.size() + 2);
    out.push_back(L'"');

    for (auto it = arg.begin(); it != arg.end(); ++it) {
        std::size_t backslashes = 0;
        while (it != arg.end() && *it == L'\\') {
            ++it;
            ++backslashes;
        }

        if (it == arg.end()) {
            out.append(backslashes * 2, L'\\');
            break;
        }

        if (*it == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(*it);
        }
    }

    out.push_back(L'"');
    return out;
}

inline std::wstring joinWindowsArgs(std::initializer_list<std::wstring_view> args) {
    std::wstring cmd;
    bool first = true;
    for (const auto arg : args) {
        if (!first) cmd.push_back(L' ');
        cmd += quoteWindowsArg(arg);
        first = false;
    }
    return cmd;
}

} // namespace island
