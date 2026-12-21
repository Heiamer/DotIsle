#include "config_backup.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace island::backup;
namespace fs = std::filesystem;

static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, (msg));           \
      ++g_failures;                                                            \
    }                                                                          \
  } while (0)

static std::string readAll(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in),
                     std::istreambuf_iterator<char>());
}

static void writeAll(const fs::path &p, std::string_view data) {
  fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

static fs::path makeTempDir(const std::string &name) {
  auto dir = fs::temp_directory_path() / ("dotisle_backup_test_" + name);
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);
  return dir;
}

int main() {
  // 1. SHA-256 standard vector ("abc") & canonical JSON checksum determinism
  {
    CHECK(
        sha256Hex("abc") ==
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        "1. SHA-256 standard vector for 'abc'");
    JsonValue a, b;
    CHECK(parseJsonStrict(R"({"b":2,"a":1,"c":true})", a), "1. parse a");
    CHECK(parseJsonStrict(R"({"c": true, "a": 1, "b": 2})", b), "1. parse b");
    CHECK(serializeCanonicalJson(a) == R"({"a":1,"b":2,"c":true})",
          "1. canonical key sorting");
    CHECK(computePayloadChecksum(a, std::nullopt) ==
              computePayloadChecksum(b, std::nullopt),
          "1. checksum invariant to key order and whitespace");
  }

  // 2. Round-trip export/import with UTF-8 BOM and rollback snapshot creation
  {
    auto dir = makeTempDir("roundtrip");
    auto settingsPath = dir / "settings.json";
    auto prefsPath = dir / "preferences.json";
    auto exportPath = dir / "exported.json";

    // Seed settings.json with UTF-8 BOM
    const std::string bomSettings =
        "\xEF\xBB\xBF{\"SettingsTheme\":\"Dark\",\"CompactWidth\":310,"
        "\"FontSize\":16,\"Language\":\"en-US\"}";
    writeAll(settingsPath, bomSettings);
    writeAll(prefsPath, R"({"schema":3,"dark":true,"monet":false})");

    auto exp = exportConfigBackup(dir, exportPath);
    CHECK(exp.success, "2. export with UTF-8 BOM succeeds");
    CHECK(exp.bundle.schemaVersion == 1, "2. schemaVersion == 1");
    CHECK(exp.bundle.appVersion == "5.6.3", "2. appVersion == 5.6.3");
    CHECK(exp.bundle.exportedAt.size() == 20 &&
              exp.bundle.exportedAt.back() == 'Z',
          "2. exportedAt is real UTC ISO-8601");
    CHECK(exp.bundle.checksum.size() == 64,
          "2. checksum is 64-char SHA-256 hex");
    CHECK(fs::exists(exportPath), "2. export file written");

    // Mutate live settings.json
    writeAll(
        settingsPath,
        R"({"SettingsTheme":"Light","CompactWidth":220,"FontSize":12,"Language":"zh-CN"})");

    // Import back (prepend UTF-8 BOM to backup file to verify BOM import)
    auto bomBackupPath = dir / "exported_bom.json";
    writeAll(bomBackupPath, std::string("\xEF\xBB\xBF") + readAll(exportPath));

    auto imp = importConfigBackupFile(dir, bomBackupPath);
    CHECK(imp.success, "2. import with UTF-8 BOM succeeds");
    CHECK(imp.language == "en-US", "2. imported language restored");
    CHECK(!imp.rollbackPath.empty() && fs::exists(imp.rollbackPath),
          "2. rollback snapshot created before import");

    JsonValue reloaded;
    CHECK(parseJsonStrict(readAll(settingsPath), reloaded),
          "2. reloaded settings valid JSON");
    CHECK(reloaded.asObject().at("SettingsTheme").asString() == "Dark",
          "2. SettingsTheme restored");
    CHECK(reloaded.asObject().at("CompactWidth").asNumber() == 310.0,
          "2. CompactWidth restored");
    CHECK(reloaded.asObject().at("FontSize").asNumber() == 16.0,
          "2. FontSize restored");
    fs::remove_all(dir);
  }

  // 3. Zero sensitive info & zero DPAPI plaintext leakage
  {
    auto dir = makeTempDir("sensitive");
    auto settingsPath = dir / "settings.json";
    const std::string rawWithSecrets = R"({
            "SettingsTheme": "Dark",
            "ProgressBarThumb": "Cookie",
            "apiKey": "sk-live-secret-1234567890",
            "authToken": "eyJhbGciOiJIUzI1NiJ9.payload.sig",
            "dpapiBlob": "AQAAANCMnd8BFdERjHoAwE/Cl+sAAAAsecret",
            "userCookie": "session=abc123",
            "customHeader": "Bearer top-secret-token",
            "AiQuotaSources": [
                {
                    "id": "src-1",
                    "name": "MyRelay",
                    "provider": "openai",
                    "enabled": true,
                    "token": "secret-relay-token",
                    "encryptedCredential": "dpapi:base64data",
                    "password": "my-password"
                }
            ]
        })";
    writeAll(settingsPath, rawWithSecrets);

    auto exp = exportConfigBackup(dir, dir / "safe.json");
    CHECK(exp.success, "3. export with sensitive fields succeeds");
    CHECK(exp.strippedSensitiveCount >= 7, "3. stripped all sensitive fields");
    CHECK(exp.json.find("sk-live-secret") == std::string::npos,
          "3. apiKey not leaked");
    CHECK(exp.json.find("eyJhbGciOiJIUzI1NiJ9") == std::string::npos,
          "3. authToken not leaked");
    CHECK(exp.json.find("AQAAANCMnd8BFdERjHoAwE") == std::string::npos,
          "3. DPAPI blob not leaked");
    CHECK(exp.json.find("session=abc123") == std::string::npos,
          "3. cookie not leaked");
    CHECK(exp.json.find("top-secret-token") == std::string::npos,
          "3. bearer token not leaked");
    CHECK(exp.json.find("secret-relay-token") == std::string::npos,
          "3. nested token not leaked");
    CHECK(exp.json.find("my-password") == std::string::npos,
          "3. nested password not leaked");
    CHECK(exp.json.find("dpapi:base64data") == std::string::npos,
          "3. dpapi prefix not leaked");
    // Non-sensitive fields preserved
    CHECK(exp.bundle.settings.asObject().at("ProgressBarThumb").asString() ==
              "Cookie",
          "3. benign ProgressBarThumb='Cookie' preserved");
    CHECK(exp.bundle.settings.asObject()
                  .at("AiQuotaSources")
                  .asArray()[0]
                  .asObject()
                  .at("name")
                  .asString() == "MyRelay",
          "3. non-sensitive AiQuotaSources metadata preserved");
    fs::remove_all(dir);
  }

  // 4. Corrupted / truncated / non-object / future schema / tampered checksum /
  // wrong type rejection
  //    AND zero-destruction guarantee for existing settings.json &
  //    preferences.json
  {
    auto dir = makeTempDir("corrupted");
    auto settingsPath = dir / "settings.json";
    auto prefsPath = dir / "preferences.json";
    const std::string originalSettings =
        "{\"SettingsTheme\":\"Dark\",\"CompactWidth\":300}\n";
    const std::string originalPrefs = "{\"schema\":3,\"dark\":true}\n";
    writeAll(settingsPath, originalSettings);
    writeAll(prefsPath, originalPrefs);

    const std::string origSettingsHash = sha256Hex(originalSettings);
    const std::string origPrefsHash = sha256Hex(originalPrefs);

    // 4a. Truncated JSON
    auto r1 = importConfigBackupBytes(
        dir, R"({"schemaVersion":1,"settings":{"CompactWidth":)");
    CHECK(!r1.success && r1.error.code == "INVALID_JSON",
          "4a. truncated JSON rejected");

    // 4b. Non-object root
    auto r2 = importConfigBackupBytes(dir, R"([1, 2, 3])");
    CHECK(!r2.success && r2.error.code == "ROOT_NOT_OBJECT",
          "4b. array root rejected");

    // 4c. Future incompatible schemaVersion
    auto r3 = importConfigBackupBytes(
        dir,
        R"({"schemaVersion":99,"appVersion":"9.0.0","exportedAt":"2026-12-20T00:00:00Z","checksum":"0000000000000000000000000000000000000000000000000000000000000000","settings":{}})");
    CHECK(!r3.success && r3.error.code == "UNSUPPORTED_SCHEMA_VERSION",
          "4c. future schema rejected");

    // 4d. Tampered checksum
    auto exp = exportConfigBackup(dir);
    CHECK(exp.success, "4d. baseline export succeeds");
    std::string tampered = exp.json;
    auto pos = tampered.find("\"CompactWidth\": 300");
    CHECK(pos != std::string::npos, "4d. found CompactWidth in export");
    if (pos != std::string::npos) {
      tampered.replace(pos, 19, "\"CompactWidth\": 399");
    }
    auto r4 = importConfigBackupBytes(dir, tampered);
    CHECK(!r4.success && r4.error.code == "CHECKSUM_MISMATCH",
          "4d. tampered checksum rejected");

    // 4e. Invalid field type (CompactWidth as string instead of number)
    JsonValue badSettings;
    parseJsonStrict(R"({"CompactWidth":"not-a-number"})", badSettings);
    const std::string badCs = computePayloadChecksum(badSettings, std::nullopt);
    const std::string badTypeJson =
        R"({"schemaVersion":1,"appVersion":"5.6.2","exportedAt":"2026-12-20T00:00:00Z","checksum":")" +
        badCs + R"(","settings":{"CompactWidth":"not-a-number"}})";
    auto r5 = importConfigBackupBytes(dir, badTypeJson);
    CHECK(!r5.success && r5.error.code == "INVALID_FIELD_TYPE",
          "4e. invalid field type rejected");

    // Verify original files are 100% byte-identical
    CHECK(
        sha256Hex(readAll(settingsPath)) == origSettingsHash,
        "4. existing settings.json byte-identical after all rejected imports");
    CHECK(sha256Hex(readAll(prefsPath)) == origPrefsHash,
          "4. existing preferences.json byte-identical after all rejected "
          "imports");
    fs::remove_all(dir);
  }

  // 5. Legacy/upgrade partial backup migration & boundary clamping
  {
    auto dir = makeTempDir("legacy");
    JsonValue legacySettings;
    parseJsonStrict(
        R"({"SettingsTheme":"Dark","CompactWidth":999,"FontSize":4,"TaskbarPosition":150,"TaskbarWidth":100,"CapsuleCornerRadius":0,"TaskbarStyle":"InvalidOld","HiddenDisplay":"InvalidOld"})",
        legacySettings);
    const std::string cs = computePayloadChecksum(legacySettings, std::nullopt);
    const std::string legacyBackup =
        R"({"schemaVersion":1,"appVersion":"5.5.0","exportedAt":"2025-10-01T12:00:00Z","checksum":")" +
        cs + R"(","settings":)" + serializeCanonicalJson(legacySettings) + "}";

    auto imp = importConfigBackupBytes(dir, legacyBackup);
    CHECK(imp.success, "5. legacy backup import succeeds");
    const auto &s = imp.normalizedSettings.asObject();
    CHECK(s.at("SettingsTheme").asString() == "Dark",
          "5. legacy user preference preserved");
    CHECK(s.at("CompactWidth").asNumber() == 420.0,
          "5. CompactWidth clamped to 420");
    CHECK(s.at("FontSize").asNumber() == 10.0, "5. FontSize clamped to 10");
    CHECK(s.at("TaskbarPosition").asNumber() == 100.0,
          "5. TaskbarPosition clamped to 100");
    CHECK(s.at("TaskbarWidth").asNumber() == 220.0,
          "5. TaskbarWidth clamped to 220");
    CHECK(s.at("CapsuleCornerRadius").asNumber() == 21.0,
          "5. CapsuleCornerRadius <= 0 reset to 21");
    CHECK(s.at("TaskbarStyle").asString() == "Transparent",
          "5. invalid TaskbarStyle normalized");
    CHECK(s.at("HiddenDisplay").asString() == "Strip",
          "5. invalid HiddenDisplay normalized");
    CHECK(s.at("Language").asString() == "zh-CN",
          "5. missing Language filled with default zh-CN");
    fs::remove_all(dir);
  }

  // 6. Factory reset: confirmation guard, rollback snapshot, and default parity
  {
    auto dir = makeTempDir("reset");
    auto settingsPath = dir / "settings.json";
    const std::string customSettings =
        "{\"SettingsTheme\":\"Dark\",\"CompactWidth\":360,\"Language\":\"en-"
        "US\"}\n";
    writeAll(settingsPath, customSettings);

    // Unconfirmed reset MUST NOT modify settings.json
    auto rNo = factoryResetConfig(dir, false);
    CHECK(!rNo.success && rNo.error.code == "CONFIRMATION_REQUIRED",
          "6. unconfirmed reset rejected");
    CHECK(readAll(settingsPath) == customSettings,
          "6. unconfirmed reset leaves settings.json untouched");

    // Confirmed reset creates rollback snapshot and writes canonical defaults
    auto rYes = factoryResetConfig(dir, true);
    CHECK(rYes.success, "6. confirmed factory reset succeeds");
    CHECK(!rYes.rollbackPath.empty() && fs::exists(rYes.rollbackPath),
          "6. rollback snapshot created before reset");
    CHECK(rYes.language == "zh-CN", "6. factory reset language is zh-CN");

    JsonValue onDisk;
    CHECK(parseJsonStrict(readAll(settingsPath), onDisk),
          "6. reset settings.json valid JSON");
    const auto &obj = onDisk.asObject();
    CHECK(obj.at("SettingsTheme").asString() == "System",
          "6. SettingsTheme reset to System");
    CHECK(obj.at("CompactWidth").asNumber() == 260.0,
          "6. CompactWidth reset to 260");
    CHECK(obj.at("FontSize").asNumber() == 14.0, "6. FontSize reset to 14");
    CHECK(obj.at("CapsuleCornerRadius").asNumber() == 21.0,
          "6. CapsuleCornerRadius reset to 21");
    CHECK(obj.at("Language").asString() == "zh-CN",
          "6. Language reset to zh-CN");
    fs::remove_all(dir);
  }

  if (g_failures == 0) {
    std::printf("[PASS] config_backup_test: all 6 test suites passed.\n");
    return 0;
  }
  std::fprintf(stderr, "[FAIL] config_backup_test: %d assertion(s) failed.\n",
               g_failures);
  return 1;
}
