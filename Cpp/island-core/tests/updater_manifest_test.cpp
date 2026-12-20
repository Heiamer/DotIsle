#include "updater_manifest_parser.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] updater_manifest_test.cpp:%d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

void testParseUrl() {
    using namespace island::updater_manifest;
    std::wstring host;
    std::wstring path;
    uint16_t port = 0;
    bool isHttps = false;

    CHECK(parseUrl(L"https://api.github.com/repos/Heiamer/DotIsle/releases?per_page=10", host, port, path, isHttps,
                   false));
    CHECK(host == L"api.github.com");
    CHECK(port == 443u);
    CHECK(path == L"/repos/Heiamer/DotIsle/releases?per_page=10");
    CHECK(isHttps);

    // Uppercase host normalization + fragment stripping.
    CHECK(parseUrl(L"HTTPS://GITHUB.COM/Heiamer/DotIsle/releases/tag/v5.6.3#notes", host, port, path, isHttps, false));
    CHECK(host == L"github.com");
    CHECK(path == L"/Heiamer/DotIsle/releases/tag/v5.6.3");

    // Local test HTTP allowed only when allowLocalTestHttp=true and host is 127.0.0.1.
    CHECK(!parseUrl(L"http://127.0.0.1:8080/manifest.txt", host, port, path, isHttps, false));
    CHECK(parseUrl(L"http://127.0.0.1:8080/manifest.txt", host, port, path, isHttps, true));
    CHECK(host == L"127.0.0.1" && port == 8080u && !isHttps && path == L"/manifest.txt");

    // Untrusted hosts, HTTP downgrade on prod host, userinfo, control chars must be rejected.
    CHECK(!parseUrl(L"https://evil.example.com/payload.zip", host, port, path, isHttps, false));
    CHECK(!parseUrl(L"http://github.com/Heiamer/DotIsle", host, port, path, isHttps, true));
    CHECK(!parseUrl(L"https://user@github.com/Heiamer/DotIsle", host, port, path, isHttps, false));
    CHECK(!parseUrl(L"https://github.com/a\r\nb", host, port, path, isHttps, false));
    CHECK(!parseUrl(L"https://github.com:99999/a", host, port, path, isHttps, false));
    CHECK(!parseUrl(L"", host, port, path, isHttps, false));
}

void testParseSemverNumsAndCompare() {
    using namespace island::updater_manifest;
    CHECK(normalizeVersion(L"  vV5.6.3-beta.1") == L"5.6.3-beta.1");

    const auto v1 = parseSemverNums(L"5.6.3");
    CHECK(v1 == (std::vector<int>{5, 6, 3}));

    const auto v2 = parseSemverNums(L"5.6");
    CHECK(v2 == (std::vector<int>{5, 6, 0}));

    const auto v3 = parseSemverNums(L"5.6.3-rc.1");
    CHECK(v3 == (std::vector<int>{5, 6, 3}));

    const auto vEmpty = parseSemverNums(L"");
    CHECK(vEmpty == (std::vector<int>{0, 0, 0}));

    CHECK(isNewerVersion(L"5.6.4", L"5.6.3"));
    CHECK(!isNewerVersion(L"5.6.3", L"5.6.3"));
    CHECK(!isNewerVersion(L"5.6.2", L"5.6.3"));
    CHECK(isNewerVersion(L"5.6.3", L"5.6.3-beta.1"));
    CHECK(!isNewerVersion(L"5.6.3-beta.1", L"5.6.3"));
}

void testExtractShaForAsset() {
    using namespace island::updater_manifest;
    const std::string sha1 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const std::string sha2 = "ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789";
    const std::string sha3 = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";
    // First line starts with UTF-8 BOM (EF BB BF).
    const std::string manifest = "\xEF\xBB\xBF" + sha1 + "  DotIsle-5.6.3-Portable.7z\r\n" + sha2 +
                                 " *DotIsle-5.6.3-Setup.exe\n" + sha3 + "  \xE7\x82\xB9\xE5\xB1\xBF-5.6.3.7z\n" +
                                 "notahash  DotIsle-5.6.3-Broken.zip\n";

    // UTF-8 BOM on first line must not break parsing.
    const auto got1 = extractShaForAsset(manifest, L"DotIsle-5.6.3-Portable.7z");
    CHECK(got1 == L"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");

    // Exact filename match with leading '*' binary marker; uppercase SHA normalized to lowercase.
    const auto got2 = extractShaForAsset(manifest, L"DotIsle-5.6.3-Setup.exe");
    CHECK(got2 == L"abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789");

    // Case mismatch must not match (aligned with updater_sec::extractShaForAssetUtf8 exact match).
    CHECK(extractShaForAsset(manifest, L"dotisle-5.6.3-setup.exe").empty());

    // Non-ASCII UTF-8 asset name must round-trip cleanly.
    const auto got3 = extractShaForAsset(manifest, L"点屿-5.6.3.7z");
    CHECK(got3 == L"fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210");

    CHECK(extractShaForAsset(manifest, L"DotIsle-5.6.3-Broken.zip").empty());
    CHECK(extractShaForAsset(manifest, L"Missing.7z").empty());
    CHECK(extractShaForAsset(manifest, L"").empty());
}

} // namespace

int main() {
    testParseUrl();
    testParseSemverNumsAndCompare();
    testExtractShaForAsset();
    if (g_failures != 0) {
        std::fprintf(stderr, "updater_manifest_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("updater_manifest_test: PASS");
    return 0;
}
