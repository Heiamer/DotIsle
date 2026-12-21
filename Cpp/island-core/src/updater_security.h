#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
// clang-format off
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
// clang-format on
#endif

namespace island::updater_sec {

inline constexpr size_t kMaxSemverLength = 32;
inline constexpr size_t kP256PublicKeyBytes = 64;
inline constexpr size_t kP256SignatureBytes = 64;

inline bool isAsciiDigit(wchar_t ch) noexcept {
  return ch >= L'0' && ch <= L'9';
}

inline bool isAsciiAlnum(wchar_t ch) noexcept {
  return (ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'z') ||
         (ch >= L'A' && ch <= L'Z');
}

inline wchar_t toAsciiLower(wchar_t ch) noexcept {
  return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a')
                                    : ch;
}

inline bool hasControlOrNul(std::wstring_view text) noexcept {
  for (wchar_t ch : text) {
    if (ch == L'\0' || ch < 0x20 || ch == 0x7F)
      return true;
  }
  return false;
}

// Strict ASCII semver matching:
//   ^\d+\.\d+\.\d+(?:-[A-Za-z0-9]+(?:\.[A-Za-z0-9]+)*)?$
// Maximum length: 32 characters. Rejects "..", "/", "\", "\"", spaces, and
// control characters.
inline bool isStrictSemver(std::wstring_view version) noexcept {
  if (version.empty() || version.size() > kMaxSemverLength)
    return false;
  size_t pos = 0;
  const size_t n = version.size();

  for (int part = 0; part < 3; ++part) {
    if (part > 0) {
      if (pos >= n || version[pos] != L'.')
        return false;
      ++pos;
    }
    const size_t start = pos;
    while (pos < n && isAsciiDigit(version[pos]))
      ++pos;
    if (pos == start || (pos - start) > 9)
      return false;
  }

  if (pos == n)
    return true;
  if (version[pos] != L'-')
    return false;
  ++pos;
  if (pos >= n)
    return false;

  for (;;) {
    const size_t segStart = pos;
    while (pos < n && isAsciiAlnum(version[pos]))
      ++pos;
    if (pos == segStart)
      return false;
    if (pos == n)
      return true;
    if (version[pos] != L'.')
      return false;
    ++pos;
    if (pos >= n)
      return false;
  }
}

inline std::wstring normalizeStrictVersion(std::wstring_view tag) {
  while (!tag.empty() &&
         (tag.front() == L'v' || tag.front() == L'V' || tag.front() == L' ')) {
    tag.remove_prefix(1);
  }
  if (!isStrictSemver(tag))
    return {};
  return std::wstring(tag);
}

inline std::wstring toAsciiLowerString(std::wstring_view text) {
  std::wstring out;
  out.reserve(text.size());
  for (wchar_t ch : text)
    out.push_back(toAsciiLower(ch));
  return out;
}

inline bool isLoopbackHost(std::wstring_view host) noexcept {
  if (host.empty())
    return false;
  const std::wstring lower = toAsciiLowerString(host);
  return lower == L"127.0.0.1" || lower == L"localhost" || lower == L"::1" ||
         lower == L"[::1]";
}

inline bool isAllowedDownloadHost(std::wstring_view host) noexcept {
  if (host.empty() || host.size() > 255)
    return false;
  for (wchar_t ch : host) {
    if (ch <= 0x20 || ch >= 0x7F || ch == L'@' || ch == L'/' || ch == L'\\' ||
        ch == L'?' || ch == L'#' || ch == L':') {
      return false;
    }
  }
  const std::wstring lower = toAsciiLowerString(host);
  static constexpr std::array<std::wstring_view, 14> kAllowedHosts = {
      // GitHub official release & CDN hosts
      L"github.com",
      L"api.github.com",
      L"objects.githubusercontent.com",
      L"release-assets.githubusercontent.com",
      L"github-releases.githubusercontent.com",
      L"codeload.github.com",
      // GitCode official release & CDN hosts
      L"gitcode.com",
      L"api.gitcode.com",
      L"raw.gitcode.com",
      L"release-assets.gitcode.com",
      L"file.gitcode.com",
      // Gitee official release & CDN hosts
      L"gitee.com",
      L"api.gitee.com",
      L"foruda.gitee.com",
  };
  return std::find(kAllowedHosts.begin(), kAllowedHosts.end(), lower) !=
         kAllowedHosts.end();
}

inline bool parseAndValidateUrl(std::wstring_view url, bool allowTestLoopback,
                                std::wstring *outHost = nullptr,
                                bool *outIsHttps = nullptr) {
  if (url.empty() || url.size() > 2048 || hasControlOrNul(url))
    return false;
  for (wchar_t ch : url) {
    if (ch == L' ' || ch == L'\t')
      return false;
  }

  const size_t schemeEnd = url.find(L"://");
  if (schemeEnd == std::wstring_view::npos || schemeEnd == 0)
    return false;
  const std::wstring scheme = toAsciiLowerString(url.substr(0, schemeEnd));
  bool isHttps = false;
  if (scheme == L"https") {
    isHttps = true;
  } else if (scheme == L"http") {
    isHttps = false;
  } else {
    return false;
  }

  const size_t authStart = schemeEnd + 3;
  if (authStart >= url.size())
    return false;
  size_t authEnd = url.find_first_of(L"/?#", authStart);
  if (authEnd == std::wstring_view::npos)
    authEnd = url.size();
  const std::wstring_view authority =
      url.substr(authStart, authEnd - authStart);
  if (authority.empty() || authority.find(L'@') != std::wstring_view::npos)
    return false;

  std::wstring_view hostView;
  std::wstring_view portView;
  if (authority.front() == L'[') {
    const size_t closeBracket = authority.find(L']');
    if (closeBracket == std::wstring_view::npos)
      return false;
    hostView = authority.substr(0, closeBracket + 1);
    if (closeBracket + 1 < authority.size()) {
      if (authority[closeBracket + 1] != L':')
        return false;
      portView = authority.substr(closeBracket + 2);
    }
  } else {
    const size_t colon = authority.find(L':');
    if (colon == std::wstring_view::npos) {
      hostView = authority;
    } else {
      hostView = authority.substr(0, colon);
      portView = authority.substr(colon + 1);
    }
  }

  if (hostView.empty())
    return false;
  if (!portView.empty()) {
    if (portView.size() > 5)
      return false;
    unsigned long portNum = 0;
    for (wchar_t ch : portView) {
      if (!isAsciiDigit(ch))
        return false;
      portNum = portNum * 10 + static_cast<unsigned long>(ch - L'0');
    }
    if (portNum == 0 || portNum > 65535)
      return false;
  }

  const bool loopback = isLoopbackHost(hostView);
  if (loopback) {
    if (!allowTestLoopback)
      return false;
  } else {
    if (!isHttps || !isAllowedDownloadHost(hostView))
      return false;
  }

  if (outHost)
    *outHost = std::wstring(hostView);
  if (outIsHttps)
    *outIsHttps = isHttps;
  return true;
}

inline std::vector<std::wstring>
normalizedPathComponents(const std::filesystem::path &p, bool &ok) {
  ok = false;
  if (p.empty())
    return {};
  std::error_code ec;
  std::filesystem::path norm = std::filesystem::weakly_canonical(p, ec);
  if (ec) {
    ec.clear();
    norm = std::filesystem::absolute(p, ec);
    if (ec)
      return {};
  }
  norm = norm.lexically_normal();

  std::vector<std::wstring> parts;
  for (const auto &part : norm) {
    const std::wstring text = part.wstring();
    if (text.empty() || text == L".")
      continue;
    if (text == L"..")
      return {};
    parts.push_back(text);
  }
  if (parts.empty())
    return {};
  ok = true;
  return parts;
}

inline bool pathComponentEquals(std::wstring_view left,
                                std::wstring_view right) noexcept {
#ifdef _WIN32
  return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
                              right.data(), static_cast<int>(right.size()),
                              TRUE) == CSTR_EQUAL;
#else
  return left == right;
#endif
}

// Returns true iff `candidate` resolves strictly inside `baseDir`
// (segment-boundary match). Prevents both ".." traversal and sibling-prefix
// bypasses such as C:\Cache2 vs C:\Cache.
inline bool isPathWithinDirectory(const std::filesystem::path &candidate,
                                  const std::filesystem::path &baseDir) {
  bool candOk = false;
  bool baseOk = false;
  const auto candParts = normalizedPathComponents(candidate, candOk);
  const auto baseParts = normalizedPathComponents(baseDir, baseOk);
  if (!candOk || !baseOk)
    return false;
  if (candParts.size() <= baseParts.size())
    return false;
  for (size_t i = 0; i < baseParts.size(); ++i) {
    if (!pathComponentEquals(candParts[i], baseParts[i]))
      return false;
  }
  return true;
}

// Quotes a single Windows command-line argument according to MSVC
// CommandLineToArgvW rules.
inline std::wstring quoteWinArg(std::wstring_view arg) {
  std::wstring out;
  out.reserve(arg.size() + 2);
  out.push_back(L'"');
  size_t backslashes = 0;
  for (wchar_t ch : arg) {
    if (ch == L'\\') {
      ++backslashes;
    } else if (ch == L'"') {
      out.append(backslashes * 2 + 1, L'\\');
      out.push_back(L'"');
      backslashes = 0;
    } else {
      if (backslashes > 0) {
        out.append(backslashes, L'\\');
        backslashes = 0;
      }
      out.push_back(ch);
    }
  }
  if (backslashes > 0) {
    out.append(backslashes * 2, L'\\');
  }
  out.push_back(L'"');
  return out;
}

inline std::string_view trimAsciiWhitespace(std::string_view text) noexcept {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t' ||
                           text.front() == '\r' || text.front() == '\n')) {
    text.remove_prefix(1);
  }
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t' ||
                           text.back() == '\r' || text.back() == '\n')) {
    text.remove_suffix(1);
  }
  return text;
}

inline bool decodeHex(std::string_view hex, std::vector<uint8_t> &out) {
  hex = trimAsciiWhitespace(hex);
  if (hex.empty() || (hex.size() % 2) != 0)
    return false;
  out.clear();
  out.reserve(hex.size() / 2);
  auto nibble = [](char c) -> int {
    if (c >= '0' && c <= '9')
      return c - '0';
    if (c >= 'a' && c <= 'f')
      return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
      return c - 'A' + 10;
    return -1;
  };
  for (size_t i = 0; i < hex.size(); i += 2) {
    const int hi = nibble(hex[i]);
    const int lo = nibble(hex[i + 1]);
    if (hi < 0 || lo < 0)
      return false;
    out.push_back(static_cast<uint8_t>((hi << 4) | lo));
  }
  return true;
}

inline std::string extractSha256FromManifest(std::string_view manifest,
                                             std::string_view assetName) {
  std::istringstream iss{std::string(manifest)};
  std::string line;
  while (std::getline(iss, line)) {
    if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
        static_cast<unsigned char>(line[1]) == 0xBB &&
        static_cast<unsigned char>(line[2]) == 0xBF) {
      line.erase(0, 3);
    }
    std::istringstream ls(line);
    std::string hash, name;
    if (ls >> hash >> name) {
      if (!name.empty() && name[0] == '*')
        name.erase(0, 1);
      if (name == assetName && hash.size() == 64) {
        bool hexOk = true;
        for (char &c : hash) {
          if (!std::isxdigit(static_cast<unsigned char>(c))) {
            hexOk = false;
            break;
          }
          c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (hexOk)
          return hash;
      }
    }
  }
  return {};
}

// Parses a hex-encoded ECDSA P-256 public key:
// - 128 hex chars: raw 64-byte uncompressed X || Y
// - 130 hex chars starting with "04": SEC1 uncompressed 0x04 || X || Y
inline bool
parseP256PublicKey(std::string_view encoded,
                   std::array<uint8_t, kP256PublicKeyBytes> &outKey) {
  std::vector<uint8_t> raw;
  if (!decodeHex(encoded, raw))
    return false;
  if (raw.size() == kP256PublicKeyBytes) {
    std::copy(raw.begin(), raw.end(), outKey.begin());
    return true;
  }
  if (raw.size() == kP256PublicKeyBytes + 1 && raw[0] == 0x04) {
    std::copy(raw.begin() + 1, raw.end(), outKey.begin());
    return true;
  }
  return false;
}

// Parses a detached ECDSA P-256 signature (r || s):
// - 64 raw binary bytes, OR
// - 128 hex characters (optional surrounding ASCII whitespace).
inline bool
parseP256Signature(std::string_view rawOrHex,
                   std::array<uint8_t, kP256SignatureBytes> &outSig) {
  if (rawOrHex.size() == kP256SignatureBytes) {
    std::transform(rawOrHex.begin(), rawOrHex.end(), outSig.begin(),
                   [](char c) {
                     return static_cast<uint8_t>(static_cast<unsigned char>(c));
                   });
    return true;
  }
  std::vector<uint8_t> decoded;
  if (!decodeHex(rawOrHex, decoded) || decoded.size() != kP256SignatureBytes)
    return false;
  std::copy(decoded.begin(), decoded.end(), outSig.begin());
  return true;
}

struct PinnedKeyConfig {
  bool enforced = false;
  std::vector<std::array<uint8_t, kP256PublicKeyBytes>> keys;
};

// Pinned ECDSA P-256 manifest signing public keys (64-byte X||Y hex, supports
// key rotation). Remains empty until maintainers add private-key signing to
// .github/workflows/windows-cpp-release.yml.
inline constexpr std::array<std::string_view, 0> kPinnedManifestPublicKeys{};

inline PinnedKeyConfig parsePinnedPublicKeysList(std::string_view rawList) {
  PinnedKeyConfig cfg;
  const std::string_view trimmed = trimAsciiWhitespace(rawList);
  if (trimmed.empty())
    return cfg;
  cfg.enforced = true;

  size_t pos = 0;
  while (pos < trimmed.size()) {
    size_t sep = trimmed.find_first_of(",;", pos);
    if (sep == std::string_view::npos)
      sep = trimmed.size();
    const std::string_view token =
        trimAsciiWhitespace(trimmed.substr(pos, sep - pos));
    if (!token.empty()) {
      std::array<uint8_t, kP256PublicKeyBytes> key{};
      if (!parseP256PublicKey(token, key)) {
        // Fail-closed: malformed pinned key configuration must reject all
        // updates.
        cfg.keys.clear();
        return cfg;
      }
      cfg.keys.push_back(key);
    }
    pos = sep + 1;
  }
  return cfg;
}

inline PinnedKeyConfig loadPinnedPublicKeys() {
  PinnedKeyConfig cfg;
  if (!kPinnedManifestPublicKeys.empty()) {
    cfg.enforced = true;
    for (const auto keyHex : kPinnedManifestPublicKeys) {
      std::array<uint8_t, kP256PublicKeyBytes> key{};
      if (!parseP256PublicKey(keyHex, key)) {
        cfg.keys.clear();
        return cfg;
      }
      cfg.keys.push_back(key);
    }
  }

  std::string envValue;
#ifdef _WIN32
  const DWORD needed =
      GetEnvironmentVariableA("DOTISLE_UPDATER_PINNED_PUBKEY", nullptr, 0);
  if (needed > 1 && needed <= 4096) {
    envValue.resize(needed - 1);
    const DWORD written = GetEnvironmentVariableA(
        "DOTISLE_UPDATER_PINNED_PUBKEY", envValue.data(), needed);
    if (written == 0 || written >= needed)
      envValue.clear();
  }
#else
  if (const char *v = std::getenv("DOTISLE_UPDATER_PINNED_PUBKEY"); v && *v) {
    envValue = v;
  }
#endif
  if (!envValue.empty()) {
    const PinnedKeyConfig envCfg = parsePinnedPublicKeysList(envValue);
    if (envCfg.enforced) {
      cfg.enforced = true;
      if (envCfg.keys.empty()) {
        cfg.keys.clear();
        return cfg;
      }
      cfg.keys.insert(cfg.keys.end(), envCfg.keys.begin(), envCfg.keys.end());
    }
  }
  return cfg;
}

#ifdef _WIN32
inline bool verifyManifestSignatureCng(
    std::string_view manifestBytes, std::string_view signatureBytes,
    const std::array<uint8_t, kP256PublicKeyBytes> &pubKeyXY) {
  if (manifestBytes.empty() || manifestBytes.size() > 16 * 1024 * 1024 ||
      signatureBytes.empty())
    return false;
  std::array<uint8_t, kP256SignatureBytes> sig{};
  if (!parseP256Signature(signatureBytes, sig))
    return false;

  // 1. Compute SHA-256 digest of manifest bytes via Windows CNG.
  BCRYPT_ALG_HANDLE hashAlg = nullptr;
  BCRYPT_HASH_HANDLE hashHandle = nullptr;
  if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(
          &hashAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
    return false;
  }
  struct AlgGuard {
    BCRYPT_ALG_HANDLE h = nullptr;
    ~AlgGuard() {
      if (h)
        BCryptCloseAlgorithmProvider(h, 0);
    }
  };
  struct HashGuard {
    BCRYPT_HASH_HANDLE h = nullptr;
    ~HashGuard() {
      if (h)
        BCryptDestroyHash(h);
    }
  };
  struct KeyGuard {
    BCRYPT_KEY_HANDLE h = nullptr;
    ~KeyGuard() {
      if (h)
        BCryptDestroyKey(h);
    }
  };
  AlgGuard hashAlgGuard{hashAlg};

  if (!BCRYPT_SUCCESS(
          BCryptCreateHash(hashAlg, &hashHandle, nullptr, 0, nullptr, 0, 0)))
    return false;
  HashGuard hashGuard{hashHandle};

  if (!BCRYPT_SUCCESS(BCryptHashData(
          hashHandle,
          reinterpret_cast<PUCHAR>(const_cast<char *>(manifestBytes.data())),
          static_cast<ULONG>(manifestBytes.size()), 0))) {
    return false;
  }
  std::array<uint8_t, 32> digest{};
  if (!BCRYPT_SUCCESS(BCryptFinishHash(hashHandle, digest.data(),
                                       static_cast<ULONG>(digest.size()), 0))) {
    return false;
  }

  // 2. Import ECDSA P-256 public key blob and verify raw (r || s) signature.
  BCRYPT_ALG_HANDLE sigAlg = nullptr;
  if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(
          &sigAlg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0))) {
    return false;
  }
  AlgGuard sigAlgGuard{sigAlg};

  std::array<uint8_t, sizeof(BCRYPT_ECCKEY_BLOB) + kP256PublicKeyBytes>
      pubBlob{};
  BCRYPT_ECCKEY_BLOB header{};
  header.dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
  header.cbKey = 32;
  std::copy_n(reinterpret_cast<const uint8_t *>(&header), sizeof(header),
              pubBlob.begin());
  std::copy(pubKeyXY.begin(), pubKeyXY.end(), pubBlob.begin() + sizeof(header));

  BCRYPT_KEY_HANDLE keyHandle = nullptr;
  if (!BCRYPT_SUCCESS(BCryptImportKeyPair(
          sigAlg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &keyHandle, pubBlob.data(),
          static_cast<ULONG>(pubBlob.size()), 0))) {
    return false;
  }
  KeyGuard keyGuard{keyHandle};

  const NTSTATUS verifyStatus = BCryptVerifySignature(
      keyHandle, nullptr, digest.data(), static_cast<ULONG>(digest.size()),
      sig.data(), static_cast<ULONG>(sig.size()), 0);
  return BCRYPT_SUCCESS(verifyStatus);
}

inline bool verifyManifestWithPinnedKeysCng(
    std::string_view manifestBytes, std::string_view signatureBytes,
    std::span<const std::array<uint8_t, kP256PublicKeyBytes>> keys) {
  if (keys.empty() || manifestBytes.empty() || signatureBytes.empty())
    return false;
  for (const auto &key : keys) {
    if (verifyManifestSignatureCng(manifestBytes, signatureBytes, key))
      return true;
  }
  return false;
}
#endif

} // namespace island::updater_sec
