#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::ai_quota {

struct CredentialEnvelope {
    std::string provider;
    std::string site;
    std::string token;

    bool operator==(const CredentialEnvelope&) const = default;
};

struct DpapiBackend {
    std::function<std::optional<std::vector<uint8_t>>(const std::vector<uint8_t>& plain)> protect;
    std::function<std::optional<std::vector<uint8_t>>(const std::vector<uint8_t>& cipher)> unprotect;
};

/// Default OS DPAPI backend (Win32 CryptProtectData / CryptUnprotectData with CRYPTPROTECT_UI_FORBIDDEN on Windows).
DpapiBackend defaultDpapiBackend();

/// Validates a 32-hex-char profile ID.
bool isValidProfileId(std::string_view id);

/// Returns path to <dataDir>/ai-quota/<id>.dpapi.
std::filesystem::path credentialFilePath(const std::filesystem::path& dataDir, std::string_view id);

/// Encrypts and atomically writes a credential envelope via DPAPI. Never writes plaintext to disk.
bool writeCredential(const std::filesystem::path& dataDir,
                     std::string_view id,
                     const CredentialEnvelope& env,
                     const DpapiBackend* backend = nullptr);

/// Reads and decrypts a DPAPI credential file, verifying provider/site match and non-empty token.
/// Safely returns std::nullopt on missing file, corrupted ciphertext, oversized file, or mismatched fields.
std::optional<CredentialEnvelope> readCredential(const std::filesystem::path& dataDir,
                                                 std::string_view id,
                                                 std::string_view expectedProvider,
                                                 std::string_view expectedSite,
                                                 const DpapiBackend* backend = nullptr);

/// Checks if a non-empty DPAPI credential file exists for the given profile ID (without decrypting).
bool hasCredentialFile(const std::filesystem::path& dataDir, std::string_view id);

/// Removes the DPAPI credential file for the given profile ID.
bool removeCredentialFile(const std::filesystem::path& dataDir, std::string_view id);

/// Masks a secret token for safe display (e.g. "sk-••••1234" or "••••"). Never returns plaintext.
std::string maskSecret(std::string_view token);

struct QuotaMetricParsed {
    std::string label;
    std::string value;
    double remainingPct = -1.0; // -1 means unknown/not a percentage; NEVER fabricate
};

struct QuotaProbeResult {
    bool ok = false;
    std::string status; // Honest status string (e.g. "已连接", "未配置凭据", "鉴权失败", "网络请求失败")
    double remainingPct = -1.0;
    std::vector<QuotaMetricParsed> metrics;
};

/// Evaluates HTTP transport & status code honestly; never fabricates fake quota on failure.
QuotaProbeResult evaluateHttpFailure(bool transportOk, int statusCode);

/// Parses provider responses strictly; returns ok=false with honest status if required fields are absent.
QuotaProbeResult parseOpenAiQuotaJson(std::string_view body);
QuotaProbeResult parseAnthropicQuotaJson(std::string_view body,
                                         std::optional<double> headerRemainingPct = std::nullopt);
QuotaProbeResult parseGeminiQuotaJson(std::string_view body);

struct SettingsCompatResult {
    enum class State { CleanInstall, UpgradedFromLegacy, Loaded, CorruptPreserved };
    State state = State::CleanInstall;
    bool preserveOriginalFile = false;
    bool aiSessionEnabled = false;
    bool aiSessionClaude = true;
    bool aiSessionCodex = true;
    bool aiSessionGemini = true;
    int64_t aiSessionActiveWindowSec = 600;
    bool aiSessionAllowApproval = true;
    bool aiSessionJumpToWindow = true;
    bool aiQuotaEnabled = false;
    std::string error;
};

/// Evaluates clean install (missing), 5.6.2 upgrade (missing AiSessionMonitor), and corrupt JSON preservation.
SettingsCompatResult loadAiSettingsCompat(const std::filesystem::path& settingsFile);

} // namespace island::ai_quota
