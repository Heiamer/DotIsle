// OTA 更新器 P0 + P1 安全单元测试（HTTPS 白名单、严格 Semver、路径边界、Windows
// 引号与 CNG 验签）。
#include "updater_security.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <shellapi.h>
#endif

namespace fs = std::filesystem;
using namespace island::updater_sec;

static int g_passed = 0;
static int g_failed = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (cond) {                                                                \
      ++g_passed;                                                              \
    } else {                                                                   \
      std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, (msg));           \
      ++g_failed;                                                              \
    }                                                                          \
  } while (0)

static void testUrlAndHostAllowlist() {
  // 1. 生产模式严禁 http://（含官方域名与回环地址）
  CHECK(!parseAndValidateUrl(
            L"http://github.com/Heiamer/DotIsle/releases/download/v5.6.3/a.zip",
            false),
        "reject http on github.com");
  CHECK(!parseAndValidateUrl(
            L"http://gitee.com/heiamer/abc/releases/download/v5.6.3/a.zip",
            false),
        "reject http on gitee.com");
  CHECK(
      !parseAndValidateUrl(
          L"http://gitcode.com/Heiamer/Dotisle/releases/download/v5.6.3/a.zip",
          false),
      "reject http on gitcode.com");
  CHECK(!parseAndValidateUrl(L"http://127.0.0.1:18080/releases", false),
        "reject http loopback when testEndpoint disabled");
  CHECK(!parseAndValidateUrl(L"http://localhost:18080/releases", false),
        "reject http localhost when testEndpoint disabled");

  // 2. 仅当显式开启本地测试端点时放行 loopback
  CHECK(parseAndValidateUrl(L"http://127.0.0.1:18080/releases", true),
        "allow http 127.0.0.1 when testEndpoint enabled");
  CHECK(parseAndValidateUrl(L"http://localhost:18080/releases", true),
        "allow http localhost when testEndpoint enabled");
  CHECK(!parseAndValidateUrl(L"http://evil.example/a.zip", true),
        "reject http non-loopback even when testEndpoint enabled");

  // 3. 拒绝非白名单 HTTPS 主机、后缀伪装、userinfo 绕过与非 HTTP(S) 协议
  CHECK(!parseAndValidateUrl(L"https://evil.example/a.zip", false),
        "reject https://evil.example");
  CHECK(!parseAndValidateUrl(L"https://github.com.evil.example/a.zip", false),
        "reject suffix spoofing");
  CHECK(!parseAndValidateUrl(L"https://evil-github.com/a.zip", false),
        "reject prefix spoofing");
  CHECK(!parseAndValidateUrl(L"https://github.com@evil.example/a.zip", false),
        "reject userinfo bypass");
  CHECK(!parseAndValidateUrl(L"file:///C:/Windows/win.ini", false),
        "reject file scheme");
  CHECK(!parseAndValidateUrl(L"ftp://github.com/a.zip", false),
        "reject ftp scheme");
  CHECK(
      !parseAndValidateUrl(L"https://github.com/a.zip\r\nX-Injected: 1", false),
      "reject CRLF in url");
  CHECK(!parseAndValidateUrl(L"", false), "reject empty url");

  // 4. 合法 GitHub / GitCode / Gitee 官方 HTTPS 域名放行
  CHECK(parseAndValidateUrl(L"https://github.com/Heiamer/DotIsle/releases/"
                            L"download/v5.6.3/LyricIsland-5.6.3-Portable.zip",
                            false),
        "allow github.com");
  CHECK(
      parseAndValidateUrl(
          L"https://api.github.com/repos/Heiamer/DotIsle/releases?per_page=10",
          false),
      "allow api.github.com");
  CHECK(parseAndValidateUrl(L"https://objects.githubusercontent.com/"
                            L"github-production-release-asset/123",
                            false),
        "allow objects.githubusercontent.com");
  CHECK(parseAndValidateUrl(L"https://release-assets.githubusercontent.com/"
                            L"github-production-release-asset/123",
                            false),
        "allow release-assets.githubusercontent.com");
  CHECK(parseAndValidateUrl(
            L"https://codeload.github.com/Heiamer/DotIsle/zip/v5.6.3", false),
        "allow codeload.github.com");
  CHECK(
      parseAndValidateUrl(
          L"https://gitcode.com/Heiamer/Dotisle/releases/download/v5.6.3/a.zip",
          false),
      "allow gitcode.com");
  CHECK(parseAndValidateUrl(L"https://api.gitcode.com/api/v5/repos/Heiamer/"
                            L"Dotisle/releases?per_page=30",
                            false),
        "allow api.gitcode.com");
  CHECK(parseAndValidateUrl(
            L"https://gitee.com/api/v5/repos/heiamer/abc/releases?per_page=10",
            false),
        "allow gitee.com");
  CHECK(parseAndValidateUrl(
            L"HTTPS://GITHUB.COM/Heiamer/DotIsle/releases/latest", false),
        "allow uppercase HTTPS/host");
}

static void testStrictSemver() {
  // 恶意版本号全部拒绝
  const std::vector<std::wstring> malicious = {
      L"v9.9.9/../../../victim",
      L"v9.9.9\\..\\..\\victim",
      L"v9.9.9\\",
      L"v9.9.9\" --target \"C:\\Canary",
      L"5.7.0-rc..1",
      L"5.7.0-",
      L"5.7.0-rc1.",
      L"5.7.0-.rc1",
      L"5.7.0-rc_1",
      L"5.6.2\n",
      L"5.6.2\r",
      L"5.6.2\t",
      L"5.6.2 ",
      L"5.6",
      L"5.6.2.1",
      L"",
      std::wstring(200, L'1'),
      L"5.6.2-" + std::wstring(194, L'a'),
      L"5.6.2-" + std::wstring(27, L'a'), // 总长 33 > 32
  };
  for (const auto &bad : malicious) {
    CHECK(!isStrictSemver(bad), "isStrictSemver rejects malicious version");
    CHECK(normalizeStrictVersion(bad).empty(),
          "normalizeStrictVersion rejects malicious version");
  }

  // 合法版本号放行
  CHECK(isStrictSemver(L"5.6.2"), "accept 5.6.2");
  CHECK(isStrictSemver(L"5.6.3-rc1"), "accept 5.6.3-rc1");
  CHECK(isStrictSemver(L"5.7.0-beta.1"), "accept 5.7.0-beta.1");
  CHECK(isStrictSemver(L"10.20.30-alpha.2.3"), "accept 10.20.30-alpha.2.3");
  CHECK(normalizeStrictVersion(L"v5.6.2") == L"5.6.2", "normalize v5.6.2");
  CHECK(normalizeStrictVersion(L"V5.6.3-rc1") == L"5.6.3-rc1",
        "normalize V5.6.3-rc1");
  CHECK(normalizeStrictVersion(L"  v5.7.0-beta.1") == L"5.7.0-beta.1",
        "normalize leading spaces + v");
  CHECK(!isStrictSemver(L"v5.6.2"), "isStrictSemver itself rejects leading v");
}

static void testPathContainment() {
  std::error_code ec;
  const fs::path root =
      fs::temp_directory_path(ec) / L"dotisle_updater_sec_test";
  const fs::path cacheDir = root / L"Cache";
  const fs::path siblingDir = root / L"Cache2";
  fs::create_directories(cacheDir, ec);
  fs::create_directories(siblingDir, ec);

  // 正常子路径放行
  CHECK(isPathWithinDirectory(cacheDir / L"DotIsle-5.6.3-update.zip", cacheDir),
        "allow direct child file");
  CHECK(isPathWithinDirectory(cacheDir / L"stage-5.6.3", cacheDir),
        "allow direct child dir");
  CHECK(isPathWithinDirectory(cacheDir / L"sub" / L"nested.txt", cacheDir),
        "allow nested child");

  // 同前缀兄弟目录绕过（Cache2 vs Cache）拒绝
  CHECK(!isPathWithinDirectory(siblingDir / L"evil.zip", cacheDir),
        "reject sibling prefix bypass Cache2 vs Cache");
  CHECK(!isPathWithinDirectory(siblingDir, cacheDir),
        "reject sibling dir itself");

  // 目录穿越（..）拒绝
  CHECK(!isPathWithinDirectory(cacheDir / L".." / L"victim", cacheDir),
        "reject parent traversal ..");
  CHECK(!isPathWithinDirectory(cacheDir / L"a" / L".." / L".." / L"victim",
                               cacheDir),
        "reject nested traversal");

  // 目录自身与空路径拒绝
  CHECK(!isPathWithinDirectory(cacheDir, cacheDir), "reject baseDir itself");
  CHECK(!isPathWithinDirectory(cacheDir / L".", cacheDir), "reject baseDir/.");
  CHECK(!isPathWithinDirectory(fs::path{}, cacheDir), "reject empty candidate");
  CHECK(!isPathWithinDirectory(cacheDir / L"a.zip", fs::path{}),
        "reject empty baseDir");

#ifdef _WIN32
  CHECK(!isPathWithinDirectory(fs::path(L"C:\\Cache2\\evil.zip"),
                               fs::path(L"C:\\Cache")),
        "reject Windows literal C:\\Cache2 vs C:\\Cache");
  CHECK(isPathWithinDirectory(fs::path(L"c:\\cache\\stage-5.6.3"),
                              fs::path(L"C:\\Cache")),
        "allow Windows case-insensitive child");
#endif

  fs::remove_all(root, ec);
}

static void testQuoteWinArg() {
  CHECK(quoteWinArg(L"") == L"\"\"", "quote empty string");
  CHECK(quoteWinArg(L"5.6.2") == L"\"5.6.2\"", "quote plain version");
  CHECK(quoteWinArg(L"C:\\Program Files\\DotIsle") ==
            L"\"C:\\Program Files\\DotIsle\"",
        "quote path with spaces");
  CHECK(quoteWinArg(L"C:\\DotIsle\\") == L"\"C:\\DotIsle\\\\\"",
        "double trailing backslash before closing quote");
  CHECK(quoteWinArg(L"a\\\\\"b") == L"\"a\\\\\\\\\\\"b\"",
        "double backslashes before embedded quote");
  CHECK(quoteWinArg(L"v9.9.9\\\" --target \"C:\\Canary") ==
            L"\"v9.9.9\\\\\\\" --target \\\"C:\\Canary\"",
        "escape embedded quotes and preceding backslashes");

#ifdef _WIN32
  // Windows 实机验证 CommandLineToArgvW 往返完全还原
  const std::vector<std::wstring> args = {
      L"",
      L"5.6.2",
      L"C:\\Program Files\\DotIsle",
      L"C:\\DotIsle\\",
      L"C:\\DotIsle\\\\",
      L"a\\\\\"b",
      L"v9.9.9\\\" --target \"C:\\Canary",
      L"quote\"only",
  };
  std::wstring cmdLine = quoteWinArg(L"DotIsle.Updater.exe");
  for (const auto &a : args) {
    cmdLine += L" ";
    cmdLine += quoteWinArg(a);
  }
  int argc = 0;
  LPWSTR *argv = CommandLineToArgvW(cmdLine.c_str(), &argc);
  CHECK(argv != nullptr && argc == static_cast<int>(args.size()) + 1,
        "CommandLineToArgvW arg count matches");
  if (argv && argc == static_cast<int>(args.size()) + 1) {
    for (size_t i = 0; i < args.size(); ++i) {
      CHECK(std::wstring(argv[i + 1]) == args[i],
            "CommandLineToArgvW round-trip exact match");
    }
  }
  if (argv)
    LocalFree(argv);
#endif
}

static void testManifestAndKeyParsing() {
  const std::string validHash =
      "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
  const std::string manifest =
      "\xEF\xBB\xBF" + validHash + " *LyricIsland-5.6.3-Portable.zip\n";
  CHECK(extractSha256FromManifest(manifest, "LyricIsland-5.6.3-Portable.zip") ==
            validHash,
        "extract sha256 with BOM and star prefix");
  CHECK(extractSha256FromManifest(manifest, "Other.zip").empty(),
        "missing asset returns empty");
  CHECK(extractSha256FromManifest("zzzz" + validHash.substr(4) +
                                      " LyricIsland-5.6.3-Portable.zip\n",
                                  "LyricIsland-5.6.3-Portable.zip")
            .empty(),
        "non-hex sha256 rejected");

  const std::string keyHex(128, 'a');
  std::array<uint8_t, kP256PublicKeyBytes> parsedKey{};
  CHECK(parseP256PublicKey(keyHex, parsedKey) && parsedKey[0] == 0xAA,
        "parse 128-hex raw P-256 key");
  CHECK(parseP256PublicKey("04" + keyHex, parsedKey) && parsedKey[0] == 0xAA,
        "parse 130-hex SEC1 P-256 key");
  CHECK(!parseP256PublicKey("02" + keyHex, parsedKey),
        "reject compressed SEC1 key");
  CHECK(!parseP256PublicKey("abcd", parsedKey), "reject short key");

  std::array<uint8_t, kP256SignatureBytes> parsedSig{};
  CHECK(parseP256Signature(std::string(64, '\x55'), parsedSig) &&
            parsedSig[0] == 0x55,
        "parse raw 64-byte sig");
  CHECK(parseP256Signature(std::string(128, 'b') + "\r\n", parsedSig) &&
            parsedSig[0] == 0xBB,
        "parse 128-hex sig");
  CHECK(!parseP256Signature("", parsedSig), "reject empty sig");
  CHECK(!parseP256Signature("short", parsedSig), "reject malformed sig");

  const auto emptyCfg = parsePinnedPublicKeysList("");
  CHECK(!emptyCfg.enforced && emptyCfg.keys.empty(),
        "empty env is not enforced");
  const auto validCfg =
      parsePinnedPublicKeysList(keyHex + "," + std::string(128, 'b'));
  CHECK(validCfg.enforced && validCfg.keys.size() == 2,
        "parse multiple pinned keys for rotation");
  const auto badCfg = parsePinnedPublicKeysList(keyHex + ",not-a-valid-key");
  CHECK(badCfg.enforced && badCfg.keys.empty(),
        "malformed pinned key fails closed");
}

#ifdef _WIN32
static bool generateEphemeralP256AndSign(
    std::string_view message,
    std::array<uint8_t, kP256PublicKeyBytes> &outPubKey,
    std::string &outRawSig) {
  BCRYPT_ALG_HANDLE sigAlg = nullptr;
  BCRYPT_ALG_HANDLE hashAlg = nullptr;
  BCRYPT_KEY_HANDLE key = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  auto cleanup = [&]() {
    if (hash)
      BCryptDestroyHash(hash);
    if (key)
      BCryptDestroyKey(key);
    if (hashAlg)
      BCryptCloseAlgorithmProvider(hashAlg, 0);
    if (sigAlg)
      BCryptCloseAlgorithmProvider(sigAlg, 0);
  };

  if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(
          &sigAlg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0)) ||
      !BCRYPT_SUCCESS(BCryptGenerateKeyPair(sigAlg, &key, 256, 0)) ||
      !BCRYPT_SUCCESS(BCryptFinalizeKeyPair(key, 0))) {
    cleanup();
    return false;
  }

  ULONG pubSize = 0;
  if (!BCRYPT_SUCCESS(BCryptExportKey(key, nullptr, BCRYPT_ECCPUBLIC_BLOB,
                                      nullptr, 0, &pubSize, 0)) ||
      pubSize != sizeof(BCRYPT_ECCKEY_BLOB) + kP256PublicKeyBytes) {
    cleanup();
    return false;
  }
  std::vector<uint8_t> pubBlob(pubSize);
  if (!BCRYPT_SUCCESS(BCryptExportKey(key, nullptr, BCRYPT_ECCPUBLIC_BLOB,
                                      pubBlob.data(), pubSize, &pubSize, 0))) {
    cleanup();
    return false;
  }
  std::copy_n(pubBlob.begin() + sizeof(BCRYPT_ECCKEY_BLOB), kP256PublicKeyBytes,
              outPubKey.begin());

  if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(
          &hashAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) ||
      !BCRYPT_SUCCESS(
          BCryptCreateHash(hashAlg, &hash, nullptr, 0, nullptr, 0, 0)) ||
      !BCRYPT_SUCCESS(BCryptHashData(
          hash, reinterpret_cast<PUCHAR>(const_cast<char *>(message.data())),
          static_cast<ULONG>(message.size()), 0))) {
    cleanup();
    return false;
  }
  std::array<uint8_t, 32> digest{};
  if (!BCRYPT_SUCCESS(BCryptFinishHash(hash, digest.data(),
                                       static_cast<ULONG>(digest.size()), 0))) {
    cleanup();
    return false;
  }

  ULONG sigSize = 0;
  if (!BCRYPT_SUCCESS(BCryptSignHash(key, nullptr, digest.data(),
                                     static_cast<ULONG>(digest.size()), nullptr,
                                     0, &sigSize, 0)) ||
      sigSize != kP256SignatureBytes) {
    cleanup();
    return false;
  }
  outRawSig.assign(sigSize, '\0');
  if (!BCRYPT_SUCCESS(BCryptSignHash(
          key, nullptr, digest.data(), static_cast<ULONG>(digest.size()),
          reinterpret_cast<PUCHAR>(outRawSig.data()), sigSize, &sigSize, 0))) {
    cleanup();
    return false;
  }
  cleanup();
  return true;
}

static void testCngManifestSignature() {
  const std::string manifest =
      "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  "
      "LyricIsland-5.6.3-Portable.zip\n";
  std::array<uint8_t, kP256PublicKeyBytes> pubKey1{};
  std::array<uint8_t, kP256PublicKeyBytes> pubKey2{};
  std::string sig1, sig2;
  CHECK(generateEphemeralP256AndSign(manifest, pubKey1, sig1),
        "CNG generate keypair 1 and sign manifest");
  CHECK(generateEphemeralP256AndSign(manifest, pubKey2, sig2),
        "CNG generate keypair 2 and sign manifest");

  // 合法签名通过（原始 64 字节）
  CHECK(verifyManifestSignatureCng(manifest, sig1, pubKey1),
        "CNG valid raw signature passes");

  // 合法签名通过（128 字符十六进制）
  std::string sig1Hex;
  static constexpr char kHex[] = "0123456789abcdef";
  for (char c : sig1) {
    const auto b = static_cast<unsigned char>(c);
    sig1Hex.push_back(kHex[b >> 4]);
    sig1Hex.push_back(kHex[b & 0x0F]);
  }
  CHECK(verifyManifestSignatureCng(manifest, sig1Hex + "\n", pubKey1),
        "CNG valid hex signature passes");

  // 篡改清单字节拒绝
  std::string tamperedManifest = manifest;
  tamperedManifest[0] = (tamperedManifest[0] == '0') ? '1' : '0';
  CHECK(!verifyManifestSignatureCng(tamperedManifest, sig1, pubKey1),
        "CNG tampered manifest rejected");

  // 篡改签名字节拒绝
  std::string tamperedSig = sig1;
  tamperedSig[10] ^= 0x01;
  CHECK(!verifyManifestSignatureCng(manifest, tamperedSig, pubKey1),
        "CNG tampered signature rejected");

  // 错误公钥拒绝
  CHECK(!verifyManifestSignatureCng(manifest, sig1, pubKey2),
        "CNG wrong public key rejected");

  // 空签名 / 空清单拒绝
  CHECK(!verifyManifestSignatureCng(manifest, "", pubKey1),
        "CNG empty signature rejected");
  CHECK(!verifyManifestSignatureCng("", sig1, pubKey1),
        "CNG empty manifest rejected");

  // 多公钥轮换测试
  const std::array<std::array<uint8_t, kP256PublicKeyBytes>, 2> rotated = {
      pubKey2, pubKey1};
  CHECK(verifyManifestWithPinnedKeysCng(manifest, sig1, rotated),
        "CNG key rotation accepts second pinned key");
  const std::array<std::array<uint8_t, kP256PublicKeyBytes>, 1> wrongOnly = {
      pubKey2};
  CHECK(!verifyManifestWithPinnedKeysCng(manifest, sig1, wrongOnly),
        "CNG key rotation rejects unpinned key");
  CHECK(!verifyManifestWithPinnedKeysCng(manifest, sig1, {}),
        "CNG empty key list fails closed");
}
#endif

int main() {
  testUrlAndHostAllowlist();
  testStrictSemver();
  testPathContainment();
  testQuoteWinArg();
  testManifestAndKeyParsing();
#ifdef _WIN32
  testCngManifestSignature();
#endif
  std::printf("updater_security_test: passed=%d failed=%d\n", g_passed,
              g_failed);
  return g_failed == 0 ? 0 : 1;
}
