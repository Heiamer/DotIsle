#include "ai_quota_core.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace island::ai_quota;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("dotisle_quota_" + tag + "_" + std::to_string(stamp));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

// Deterministic mock DPAPI backend (with magic header + checksum) for non-Windows sandbox testing.
// On Windows, testDpapiRoundTrip also exercises real Win32 CryptProtectData / CryptUnprotectData!
DpapiBackend makeMockDpapi() {
    DpapiBackend b;
    b.protect = [](const std::vector<uint8_t>& plain) -> std::optional<std::vector<uint8_t>> {
        std::vector<uint8_t> out;
        out.reserve(plain.size() + 5);
        out.push_back('D');
        out.push_back('P');
        out.push_back('A');
        out.push_back('P');
        uint8_t cksum = 0;
        for (uint8_t byte : plain) {
            uint8_t enc = static_cast<uint8_t>(byte ^ 0x5Au);
            cksum ^= enc;
            out.push_back(enc);
        }
        out.push_back(cksum);
        return out;
    };
    b.unprotect = [](const std::vector<uint8_t>& cipher) -> std::optional<std::vector<uint8_t>> {
        if (cipher.size() < 6) return std::nullopt;
        if (cipher[0] != 'D' || cipher[1] != 'P' || cipher[2] != 'A' || cipher[3] != 'P') return std::nullopt;
        uint8_t cksum = 0;
        std::vector<uint8_t> plain;
        plain.reserve(cipher.size() - 5);
        for (size_t i = 4; i + 1 < cipher.size(); ++i) {
            cksum ^= cipher[i];
            plain.push_back(static_cast<uint8_t>(cipher[i] ^ 0x5Au));
        }
        if (cksum != cipher.back()) return std::nullopt;
        return plain;
    };
    return b;
}

void testDpapiRoundTripAndCorruptCiphertext() {
    TempDir tmp("dpapi");
    const std::string id = "0123456789abcdef0123456789abcdef";
    const CredentialEnvelope env{"openai", "", "sk-live-secret-token-9876"};

#ifdef _WIN32
    const DpapiBackend* backend = nullptr; // Real Win32 DPAPI on Windows!
#else
    auto mock = makeMockDpapi();
    const DpapiBackend* backend = &mock;
#endif

    CHECK(isValidProfileId(id));
    CHECK(!isValidProfileId("not-valid"));
    CHECK(!hasCredentialFile(tmp.path, id));

    // Write encrypted credential
    CHECK(writeCredential(tmp.path, id, env, backend));
    CHECK(hasCredentialFile(tmp.path, id));

    // Verify plaintext token NEVER appears on disk
    auto filePath = credentialFilePath(tmp.path, id);
    {
        std::ifstream f(filePath, std::ios::binary);
        std::string diskRaw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(diskRaw.find("sk-live-secret-token-9876") == std::string::npos);
    }

    // Decrypt roundtrip succeeds
    auto decoded = readCredential(tmp.path, id, "openai", "", backend);
    CHECK(decoded.has_value());
    CHECK(*decoded == env);

    // Mismatched provider or site MUST be rejected
    CHECK(!readCredential(tmp.path, id, "anthropic", "", backend).has_value());
    CHECK(!readCredential(tmp.path, id, "openai", "https://evil.example", backend).has_value());

    // Corrupted ciphertext (bit flip) MUST fail gracefully without crash
    {
        std::fstream f(filePath, std::ios::binary | std::ios::in | std::ios::out);
        f.seekp(4);
        char bad = static_cast<char>(0xFF);
        f.write(&bad, 1);
    }
    CHECK(!readCredential(tmp.path, id, "openai", "", backend).has_value());

    // Truncated/garbage file MUST fail gracefully
    {
        std::ofstream f(filePath, std::ios::binary | std::ios::trunc);
        f << "corrupt";
    }
    CHECK(!readCredential(tmp.path, id, "openai", "", backend).has_value());

    // Remove credential
    CHECK(removeCredentialFile(tmp.path, id));
    CHECK(!hasCredentialFile(tmp.path, id));

    // Masking never exposes plaintext
    CHECK(maskSecret("") == "未配置");
    CHECK(maskSecret("short") == "••••••••");
    auto masked = maskSecret("sk-live-secret-token-9876");
    CHECK(masked == "sk-••••9876");
    CHECK(masked.find("secret") == std::string::npos);
}

void testZeroFakeQuotaOnErrorsAndMissingFields() {
    // Network failure
    auto netErr = evaluateHttpFailure(false, 0);
    CHECK(!netErr.ok);
    CHECK(netErr.remainingPct < 0.0);
    CHECK(netErr.metrics.empty());
    CHECK(netErr.status == "网络请求失败");

    // Auth failure (401 / 403)
    auto authErr = evaluateHttpFailure(true, 401);
    CHECK(!authErr.ok);
    CHECK(authErr.remainingPct < 0.0);
    CHECK(authErr.status == "鉴权失败，请检查凭据");

    auto forbiddenErr = evaluateHttpFailure(true, 403);
    CHECK(!forbiddenErr.ok);
    CHECK(forbiddenErr.remainingPct < 0.0);

    // Rate limited (429)
    auto rlErr = evaluateHttpFailure(true, 429);
    CHECK(!rlErr.ok);
    CHECK(rlErr.remainingPct < 0.0);

    // OpenAI missing fields / invalid JSON -> NEVER fabricate percentage
    auto oaMissing = parseOpenAiQuotaJson(R"({"object":"list","data":[]})");
    CHECK(!oaMissing.ok);
    CHECK(oaMissing.remainingPct < 0.0);
    CHECK(oaMissing.metrics.empty());

    auto oaBad = parseOpenAiQuotaJson("not json");
    CHECK(!oaBad.ok);
    CHECK(oaBad.remainingPct < 0.0);

    // OpenAI valid response -> exact real calculation
    auto oaValid = parseOpenAiQuotaJson(R"({"total_granted":100.0,"total_used":25.0,"total_available":75.0})");
    CHECK(oaValid.ok);
    CHECK(oaValid.remainingPct > 74.9 && oaValid.remainingPct < 75.1);
    CHECK(!oaValid.metrics.empty());

    // Anthropic missing fields -> no fake quota
    auto antMissing = parseAnthropicQuotaJson(R"({"data":[{"id":"claude-3"}]})");
    CHECK(!antMissing.ok);
    CHECK(antMissing.remainingPct < 0.0);

    // Gemini missing fields -> no fake quota
    auto gmMissing = parseGeminiQuotaJson(R"({"models":[]})");
    CHECK(!gmMissing.ok);
    CHECK(gmMissing.remainingPct < 0.0);

    // Gemini valid fraction -> exact calculation
    auto gmValid = parseGeminiQuotaJson(R"({"remainingFraction":0.62})");
    CHECK(gmValid.ok);
    CHECK(gmValid.remainingPct > 61.9 && gmValid.remainingPct < 62.1);
}

void testThreeStateSettingsCompatibility() {
    TempDir tmp("settings_compat");
    auto settingsPath = tmp.path / "settings.json";

    // State 1: Clean install (no settings.json)
    auto s1 = loadAiSettingsCompat(settingsPath);
    CHECK(s1.state == SettingsCompatResult::State::CleanInstall);
    CHECK(!s1.preserveOriginalFile);
    CHECK(!s1.aiSessionEnabled);
    CHECK(!s1.aiQuotaEnabled);

    // State 2: Upgrade from 5.6.2 (legacy settings.json without AiSessionMonitor)
    {
        std::ofstream f(settingsPath, std::ios::binary | std::ios::trunc);
        f << R"({"AiQuotaMonitor":{"enabled":true,"codex":true},"AiQuotaSources":[],"IslandOpacity":100})";
    }
    auto s2 = loadAiSettingsCompat(settingsPath);
    CHECK(s2.state == SettingsCompatResult::State::UpgradedFromLegacy);
    CHECK(!s2.preserveOriginalFile);
    CHECK(!s2.aiSessionEnabled);
    CHECK(s2.aiQuotaEnabled);

    // State 3: Corrupt settings.json (invalid JSON) -> preserve original file, safe defaults
    const std::string corruptRaw = "{ \"AiQuotaMonitor\": [broken";
    {
        std::ofstream f(settingsPath, std::ios::binary | std::ios::trunc);
        f << corruptRaw;
    }
    auto s3 = loadAiSettingsCompat(settingsPath);
    CHECK(s3.state == SettingsCompatResult::State::CorruptPreserved);
    CHECK(s3.preserveOriginalFile);
    CHECK(!s3.aiSessionEnabled);
    CHECK(!s3.error.empty());
    // Original file bytes MUST be completely untouched
    {
        std::ifstream f(settingsPath, std::ios::binary);
        std::string after((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(after == corruptRaw);
    }
}

} // namespace

int main() {
    testDpapiRoundTripAndCorruptCiphertext();
    testZeroFakeQuotaOnErrorsAndMissingFields();
    testThreeStateSettingsCompatibility();
    std::printf("ai_quota_test: ALL 3 TEST GROUPS PASSED\n");
    return 0;
}
