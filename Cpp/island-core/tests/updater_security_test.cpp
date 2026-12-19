// Unit tests for OTA transport security, host allowlist, redirect safety, and manifest signature verification.
// Compiles both under MSVC (Windows CTest with live BCrypt ECDSA P-256 verification) and
// cross-platform C++23 compilers for policy/parser verification.
#include "updater_security.h"
#include <cstdio>
#include <string>

using namespace island::updater_sec;

static int g_failures = 0;

#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg);                                               \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

int main() {
    // 1. Cleartext HTTP rejection in production
    {
        CHECK(!isAllowedUpdateUrl(
                  L"http://github.com/Heiamer/DotIsle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip", false),
              "1. reject http://github.com in production");
        CHECK(!isAllowedUpdateUrl(L"http://api.gitcode.com/api/v5/repos/Heiamer/Dotisle/releases", false),
              "1. reject http://api.gitcode.com in production");
        CHECK(!isAllowedUpdateUrl(L"http://gitee.com/api/v5/repos/heiamer/abc/releases", false),
              "1. reject http://gitee.com in production");
        CHECK(!isAllowedUpdateUrl(L"http://127.0.0.1:8080/releases", false),
              "1. reject http://127.0.0.1 when test endpoint is not configured");
        CHECK(!isAllowedUpdateUrl(L"https://127.0.0.1:8443/releases", false),
              "1. reject https://127.0.0.1 when test endpoint is not configured");
        CHECK(!isAllowedUpdateUrl(L"ftp://github.com/Heiamer/DotIsle/releases", false), "1. reject non-HTTP(S) scheme");
    }

    // 2. Preserved http://127.0.0.1 loopback support when testEndpoint is active,
    //    while still blocking cleartext non-loopback hosts.
    {
        ParsedUpdateUrl parsed;
        CHECK(isAllowedUpdateUrl(L"http://127.0.0.1:18080/releases", true, &parsed),
              "2. allow http://127.0.0.1:<port> in test mode");
        CHECK(!parsed.isHttps && parsed.host == L"127.0.0.1" && parsed.port == 18080 && parsed.path == L"/releases",
              "2. parsed loopback components match");
        CHECK(!isAllowedUpdateUrl(L"http://github.com/Heiamer/DotIsle/releases", true),
              "2. reject cleartext non-loopback host even in test mode");
        CHECK(!isAllowedUpdateUrl(L"http://127.0.0.1:18080@evil.example/releases", true),
              "2. reject userinfo smuggling on loopback URL");
        CHECK(!isAllowedUpdateUrl(L"http://localhost:18080/releases", true),
              "2. reject non-127.0.0.1 hostname over HTTP in test mode");
    }

    // 3. Official mirror and CDN host allowlist
    {
        CHECK(isAllowedUpdateUrl(L"https://api.github.com/repos/Heiamer/DotIsle/releases?per_page=10", false),
              "3. allow api.github.com");
        CHECK(isAllowedUpdateUrl(
                  L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip", false),
              "3. allow github.com");
        CHECK(isAllowedUpdateUrl(
                  L"https://objects.githubusercontent.com/github-production-release-asset-2e65be/test.zip", false),
              "3. allow objects.githubusercontent.com");
        CHECK(isAllowedUpdateUrl(
                  L"https://release-assets.githubusercontent.com/github-production-release-asset/test.zip", false),
              "3. allow release-assets.githubusercontent.com");
        CHECK(isAllowedUpdateUrl(L"https://api.gitcode.com/api/v5/repos/Heiamer/Dotisle/releases", false),
              "3. allow api.gitcode.com");
        CHECK(
            isAllowedUpdateUrl(
                L"https://gitcode.com/Heiamer/Dotisle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip", false),
            "3. allow gitcode.com");
        CHECK(isAllowedUpdateUrl(L"https://gitee.com/api/v5/repos/heiamer/abc/releases", false), "3. allow gitee.com");
        CHECK(isAllowedUpdateUrl(L"https://foruda.gitee.com/attach_file/test.zip", false), "3. allow foruda.gitee.com");
        CHECK(isAllowedUpdateUrl(L"HTTPS://Objects.GitHubUserContent.com./asset.zip", false),
              "3. normalize uppercase host and trailing dot");
    }

    // 4. Disallowed download hosts and authority tricks
    {
        CHECK(!isAllowedUpdateUrl(L"https://evil.example.com/LyricIsland-5.6.3-Portable.zip", false),
              "4. reject arbitrary host");
        CHECK(!isAllowedUpdateUrl(L"https://github.com.evil.example/LyricIsland-5.6.3-Portable.zip", false),
              "4. reject suffix-spoofed host");
        CHECK(!isAllowedUpdateUrl(L"https://evil-github.com/LyricIsland-5.6.3-Portable.zip", false),
              "4. reject prefix-spoofed host");
        CHECK(!isAllowedUpdateUrl(L"https://github.com@evil.example/LyricIsland-5.6.3-Portable.zip", false),
              "4. reject userinfo in HTTPS URL");
        CHECK(!isAllowedUpdateUrl(L"https://github.com\\@evil.example/a", false), "4. reject backslash in authority");
        CHECK(!isAllowedUpdateUrl(L"https://evil.example.com/LyricIsland-5.6.3-Portable.zip", true),
              "4. reject arbitrary host even in test mode");
    }

    // 5. Redirect policy: allow HTTPS->HTTPS to allowlisted CDN, block HTTPS->HTTP downgrade and evil host
    {
        CHECK(isAllowedRedirect(
                  L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip",
                  L"https://objects.githubusercontent.com/github-production-release-asset/foo", false),
              "5. allow HTTPS redirect from github.com to objects.githubusercontent.com");
        CHECK(!isAllowedRedirect(
                  L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip",
                  L"http://objects.githubusercontent.com/github-production-release-asset/foo", false),
              "5. reject HTTPS-to-HTTP downgrade redirect in production");
        CHECK(!isAllowedRedirect(L"https://127.0.0.1:8443/package", L"http://127.0.0.1:8080/package", true),
              "5. reject HTTPS-to-HTTP downgrade redirect even in test mode");
        CHECK(!isAllowedRedirect(
                  L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip",
                  L"https://attacker.example/payload.zip", false),
              "5. reject HTTPS redirect to disallowed host");
        CHECK(isAllowedRedirect(L"http://127.0.0.1:18080/package", L"http://127.0.0.1:18080/package-final", true),
              "5. allow loopback-to-loopback redirect in test mode");
        CHECK(!isAllowedRedirect(L"http://127.0.0.1:18080/package", L"http://attacker.example/package", true),
              "5. reject loopback redirect to external host in test mode");
    }

    // 6. Detached signature parsing & key-rotation slot selection
    const std::string sampleManifest =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  LyricIsland-5.6.3-Portable.zip\n";
    const std::string primaryHex = "8021c00d05291734b25856d2dbf10ad38731138a7426539dad92815f173118f0"
                                   "675a8d327bec404a3dcfad662c70ce0fa75796f234f83ea4fbc605a8671e7e04";
    const std::string nextHex = "fcd09269fbbd84a943a312bc2c706f82e1b9419b14123829963f5057357628dd"
                                "800f859588775447f8465a9043d718c367fc6362159acdbe1dcb664e3b9ebde2";
    const std::string sigPrimary =
        "dotisle-sig-v1\n"
        "alg=ecdsa-p256-sha256\n"
        "key=dotisle-test-primary\n"
        "sig=bpgKAh6DnJrwbkmaUlEohAkCqy0JbmKcrkSTIHrGtZCFFFUS7mHkmXhCznDlkgpT/p4oUQYzaBoScKr1oEyn7w==\n";
    const std::string sigNext =
        "dotisle-sig-v1\r\n"
        "alg=ecdsa-p256-sha256\r\n"
        "key=dotisle-test-next\r\n"
        "sig=8uVTKzXZg2NzU8yqOkIYzr1+ys80F8/PdLExkSoqcXyyVoPFsEndWpjDgtagzE1jfETqPJSoIRgGRDU4+gfo8Q==\r\n";

    {
        DetachedSignature parsed;
        CHECK(parseDetachedSignature(sigPrimary, parsed), "6. parse valid LF detached signature");
        CHECK(parsed.keyId == "dotisle-test-primary", "6. keyId matches");
        CHECK(parseDetachedSignature(sigNext, parsed), "6. parse valid CRLF detached signature");
        CHECK(parsed.keyId == "dotisle-test-next", "6. rollover keyId matches");

        CHECK(!parseDetachedSignature("", parsed), "6. reject empty signature");
        CHECK(!parseDetachedSignature("bad-header\nalg=ecdsa-p256-sha256\nkey=k\nsig=AAAA\n", parsed),
              "6. reject wrong header");
        CHECK(!parseDetachedSignature("dotisle-sig-v1\nalg=rsa-pkcs1\nkey=k\nsig=AAAA\n", parsed),
              "6. reject unsupported alg");
        CHECK(!parseDetachedSignature("dotisle-sig-v1\nalg=ecdsa-p256-sha256\nkey=k\nsig=not-base64!!\n", parsed),
              "6. reject invalid base64");
        CHECK(!parseDetachedSignature("dotisle-sig-v1\nalg=ecdsa-p256-sha256\nkey=k\nsig=AAAA\n", parsed),
              "6. reject non-64-byte signature");

        // Manifest SHA-256 extraction
        CHECK(extractShaForAssetUtf8(sampleManifest, "LyricIsland-5.6.3-Portable.zip") ==
                  "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
              "6. extract SHA-256 for matching asset");
        CHECK(extractShaForAssetUtf8(sampleManifest, "Other.zip").empty(), "6. return empty for missing asset");

        // Key-rotation slot ordering and inactive slot filtering
        CHECK(isPinnedKeyActive(kPinnedManifestKeys[0]), "6. primary pinned key slot is active");
        CHECK(!isPinnedKeyActive(kPinnedManifestKeys[1]), "6. default rollover slot is inactive");
        const auto defaultKeys = selectVerificationKeys("dotisle-ota-2026-primary", kPinnedManifestKeys);
        CHECK(defaultKeys.size() == 1 && defaultKeys[0].keyId == "dotisle-ota-2026-primary",
              "6. only active pinned slot returned when rollover slot is zero");

        std::vector<uint8_t> nextBytes;
        CHECK(decodeHexBytes(nextHex, nextBytes) && nextBytes.size() == 64, "6. decode rollover pubkey hex");
        std::array<PinnedPublicKey, 2> rolloverPinned = kPinnedManifestKeys;
        rolloverPinned[0].keyId = "dotisle-test-primary";
        rolloverPinned[1].keyId = "dotisle-test-next";
        std::copy_n(nextBytes.begin(), 64, rolloverPinned[1].xy.begin());

        const auto ordered = selectVerificationKeys("dotisle-test-next", rolloverPinned);
        CHECK(ordered.size() == 2 && ordered[0].keyId == "dotisle-test-next" &&
                  ordered[1].keyId == "dotisle-test-primary",
              "6. matching rollover keyId prioritized first with fallback to primary");

        CHECK(selectVerificationKeys("any", kPinnedManifestKeys, "not-valid-hex").empty(),
              "6. invalid test public key hex fails closed");
        const auto testKeys = selectVerificationKeys("any", kPinnedManifestKeys, primaryHex);
        CHECK(testKeys.size() == 1 && testKeys[0].keyId == "dotisle-test-key",
              "6. valid test public key override returns only the test key");
    }

#ifdef _WIN32
    // 7. Live Windows CNG BCrypt ECDSA P-256 verification (primary, rollover, tampered)
    {
        std::vector<uint8_t> nextBytes;
        CHECK(decodeHexBytes(nextHex, nextBytes) && nextBytes.size() == 64, "7. decode next pubkey");
        std::array<PinnedPublicKey, 2> rolloverPinned = kPinnedManifestKeys;
        rolloverPinned[0].keyId = "dotisle-test-primary";
        rolloverPinned[1].keyId = "dotisle-test-next";
        std::copy_n(nextBytes.begin(), 64, rolloverPinned[1].xy.begin());

        CHECK(verifyManifestSignature(sampleManifest, sigPrimary, {}, rolloverPinned),
              "7. BCrypt verifies valid signature with primary pinned key");
        CHECK(verifyManifestSignature(sampleManifest, sigNext, {}, rolloverPinned),
              "7. BCrypt verifies valid signature with rollover pinned key");
        CHECK(verifyManifestSignature(sampleManifest, sigPrimary, primaryHex),
              "7. BCrypt verifies valid signature with test public key override");
        CHECK(!verifyManifestSignature(sampleManifest, sigPrimary, nextHex),
              "7. BCrypt rejects signature signed by different key");

        const std::string tamperedManifest =
            "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff  LyricIsland-5.6.3-Portable.zip\n";
        CHECK(!verifyManifestSignature(tamperedManifest, sigPrimary, primaryHex),
              "7. BCrypt rejects tampered manifest");

        std::string tamperedSig = sigPrimary;
        const size_t sigPos = tamperedSig.find("sig=");
        tamperedSig[sigPos + 4] = (tamperedSig[sigPos + 4] == 'A') ? 'B' : 'A';
        CHECK(!verifyManifestSignature(sampleManifest, tamperedSig, primaryHex),
              "7. BCrypt rejects tampered signature");
    }
#endif

    if (g_failures > 0) {
        std::fprintf(stderr, "updater_security_test FAILED (%d failures)\n", g_failures);
        return 1;
    }
    std::printf("updater_security_test PASSED\n");
    return 0;
}
