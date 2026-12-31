#include "clipboard_history_core.h"
#include "config_backup.h"
#include "dotisle_version.h"
#include "pipe_framing.h"
#include "settings_merge.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#ifndef _WIN32
#include <unistd.h>
#endif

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
    CHECK(exp.bundle.appVersion == DOTISLE_VERSION_STR,
          "2. appVersion == DOTISLE_VERSION_STR");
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

  // 7. Dated filename + strict stripping of mail auth codes, IMAP passwords,
  //    API keys, cookies, DPAPI blobs, third-party raw configs, and log/cache
  //    paths (100% zero leakage + category summary)
  {
    const std::string fname = defaultBackupFilename();
    CHECK(fname.starts_with("dotisle-backup-") && fname.ends_with(".json") &&
              fname.size() == 28,
          "7. defaultBackupFilename matches dotisle-backup-YYYYMMDD.json");

    auto dir = makeTempDir("strict_strip");
    const std::string dirtySettings = R"({
      "SettingsTheme": "Dark",
      "MailExtensionEnabled": true,
      "AiQuotaMonitor": {"enabled": true, "claude": true},
      "mailAuthCode": "mail-auth-secret-9988",
      "imapPassword": "imap-pass-secret-7766",
      "openaiApiKey": "sk-proj-secret-abcdef123456",
      "sessionCookie": "session=xyz987654; HttpOnly",
      "dpapiCipher": "AQAAANCMnd8BFdERjHoAwE/Cl+sAAAAdirtyblob",
      "thirdPartyConfig": "{\"raw\":\"secret-thirdparty-payload\"}",
      "loginState": "logged-in-secret-state",
      "logPath": "C:\\Users\\alice\\AppData\\Local\\Temp\\dotisle-debug.log",
      "cacheDir": "/tmp/dotisle-cache/tokens",
      "customNote": "C:\\Users\\alice\\AppData\\Local\\Temp\\trace.log",
      "MailAccounts": [
        {
          "id": "m1",
          "name": "WorkMail",
          "imapHost": "imap.example.org",
          "imapPort": 993,
          "useTls": true,
          "imapPassword": "nested-imap-password-111",
          "authCode": "nested-mail-auth-code-222",
          "unexpectedSecretField": "should-be-dropped-by-allowlist"
        }
      ],
      "AiQuotaSources": [
        {
          "id": "q1",
          "name": "RelayOne",
          "provider": "openai",
          "enabled": true,
          "url": "https://relay.example.org/v1?api_key=leaked_in_url",
          "rawConfig": "third-party-raw-secret",
          "customHidden": "dropped-by-allowlist"
        }
      ],
      "CalendarSources": [
        {
          "id": "c1",
          "name": "TeamCal",
          "enabled": true,
          "url": "https://cal.example.org/private-secret-token/basic.ics"
        }
      ]
    })";
    writeAll(dir / "settings.json", dirtySettings);

    auto exp = exportConfigBackup(dir, dir / fname);
    CHECK(exp.success, "7. export dirty settings succeeds");
    CHECK(exp.strippedSensitiveCount >= 14, "7. stripped all sensitive fields");
    const std::vector<std::string> forbidden = {
        "mail-auth-secret-9988",
        "imap-pass-secret-7766",
        "sk-proj-secret-abcdef123456",
        "session=xyz987654",
        "AQAAANCMnd8BFdERjHoAwE",
        "secret-thirdparty-payload",
        "logged-in-secret-state",
        "dotisle-debug.log",
        "/tmp/dotisle-cache",
        "trace.log",
        "nested-imap-password-111",
        "nested-mail-auth-code-222",
        "should-be-dropped-by-allowlist",
        "leaked_in_url",
        "third-party-raw-secret",
        "dropped-by-allowlist",
        "private-secret-token"};
    for (const auto &secret : forbidden) {
      CHECK(exp.json.find(secret) == std::string::npos,
            ("7. zero leakage for: " + secret).c_str());
    }
    CHECK(!exp.strippedCategories.empty(),
          "7. strippedCategories populated in export result");
    CHECK(exp.reenterCredentials.size() >= 3,
          "7. reenterCredentials populated for mail/ai/api/calendar");
    // Safe metadata preserved
    const auto &mAcc =
        exp.bundle.settings.asObject().at("MailAccounts").asArray()[0].asObject();
    CHECK(mAcc.at("imapHost").asString() == "imap.example.org",
          "7. safe MailAccounts imapHost preserved");
    CHECK(!mAcc.contains("unexpectedSecretField"),
          "7. allowlist dropped unknown MailAccounts field");
    fs::remove_all(dir);
  }

  // 8. Clipboard history & images export/import (both modes) + corrupted/oversized
  //    image skipping + path traversal rejection
  {
    auto srcDir = makeTempDir("clip_src");
    auto dstDir = makeTempDir("clip_dst");
    writeAll(srcDir / "settings.json",
             R"({"SettingsTheme":"Dark","ClipboardHistoryEnabled":true})");
    writeAll(srcDir / "clipboard_history.json",
             R"([
               {"id":"clip-1","text":"Hello DotIsle Migration","pinned":true,"copiedAt":1700000001},
               {"id":"clip-2","text":"sk-live-secret-should-not-export","pinned":false,"copiedAt":1700000002},
               {"id":"clip-3","text":"Screenshot note","imagePath":"clipboard_images/shot1.png","pinned":false,"copiedAt":1700000003},
               {"id":"clip-4","text":"Traversal attempt","imagePath":"../evil.png","pinned":false,"copiedAt":1700000004}
             ])");

    // Valid minimal PNG header + bytes
    const std::string validPng("\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDRfake_png_body",
                               29);
    writeAll(srcDir / "clipboard_images" / "shot1.png", validPng);
    // Corrupted image (bad magic)
    writeAll(srcDir / "clipboard_images" / "corrupt.png", "NOT_A_REAL_PNG_FILE");
    // Oversized image (> 2 MB)
    std::string hugePng("\x89PNG\r\n\x1a\n", 8);
    hugePng.append(kMaxSingleClipboardImageBytes + 128, 'A');
    writeAll(srcDir / "clipboard_images" / "huge.png", hugePng);

    // 8a. Mode without clipboard
    ExportOptions optNoClip;
    optNoClip.includeClipboard = false;
    optNoClip.includeClipboardImages = false;
    auto expNo =
        exportConfigBackupWithOptions(srcDir, srcDir / "no_clip.json", nullptr, optNoClip);
    CHECK(expNo.success, "8a. export without clipboard succeeds");
    CHECK(!expNo.bundle.clipboard.has_value(),
          "8a. clipboard omitted when includeClipboard=false");
    CHECK(expNo.clipboardEntryCount == 0 && expNo.clipboardImageCount == 0,
          "8a. clipboard counts are 0");

    // 8b. Mode with clipboard + images
    ExportOptions optWithClip;
    optWithClip.includeClipboard = true;
    optWithClip.includeClipboardImages = true;
    auto expYes = exportConfigBackupWithOptions(
        srcDir, srcDir / "with_clip.json", nullptr, optWithClip);
    CHECK(expYes.success, "8b. export with clipboard & images succeeds");
    CHECK(expYes.bundle.clipboard.has_value(), "8b. clipboard present");
    CHECK(expYes.clipboardEntryCount == 3,
          "8b. sensitive clipboard entry skipped (3 of 4 kept)");
    CHECK(expYes.json.find("sk-live-secret-should-not-export") ==
              std::string::npos,
          "8b. sensitive clipboard text not leaked");
    CHECK(expYes.clipboardImageCount == 1,
          "8b. only valid shot1.png packaged");
    CHECK(expYes.skippedImageCount >= 2,
          "8b. corrupt & huge images safely skipped");

    // Import into clean dstDir and verify restoration
    auto imp = importConfigBackupFile(dstDir, srcDir / "with_clip.json");
    CHECK(imp.success, "8b. import with clipboard & images succeeds");
    CHECK(imp.clipboardRestoredCount == 3, "8b. 3 clipboard entries restored");
    CHECK(imp.clipboardImageRestoredCount == 1,
          "8b. 1 clipboard image restored");
    CHECK(readAll(dstDir / "clipboard_images" / "shot1.png") == validPng,
          "8b. restored PNG bytes match original");

    // 8c. Path traversal attack in backup JSON MUST be rejected with zero mutation
    const std::string prevSettings = readAll(dstDir / "settings.json");
    JsonValue evilClip;
    parseJsonStrict(
        R"({"entries":[{"id":"e1","text":"hi","imagePath":"../escape.png"}],"images":[{"name":"../escape.png","dataBase64":")" +
            base64Encode(validPng) + R"("}]})",
        evilClip);
    JsonValue okSettings = defaultSettingsObject();
    const std::string evilCs =
        computePayloadChecksum(okSettings, std::nullopt, evilClip);
    const std::string evilBundle =
        R"({"schemaVersion":1,"appVersion":"5.6.3","exportedAt":"2026-12-21T00:00:00Z","checksum":")" +
        evilCs + R"(","settings":)" + serializeCanonicalJson(okSettings) +
        R"(,"clipboard":)" + serializeCanonicalJson(evilClip) + "}";
    auto evilImp = importConfigBackupBytes(dstDir, evilBundle);
    CHECK(!evilImp.success && evilImp.error.code == "UNSAFE_IMAGE_PATH",
          "8c. path traversal in clipboard image rejected");
    CHECK(readAll(dstDir / "settings.json") == prevSettings,
          "8c. existing settings untouched after path traversal rejection");
    CHECK(!fs::exists(dstDir / "escape.png"),
          "8c. no escaped file written");

    fs::remove_all(srcDir);
    fs::remove_all(dstDir);
  }

  // 9. Two-phase transactional crash recovery & rollback
  {
    auto dir = makeTempDir("tx_crash");
    const std::string origSettings =
        "{\"SettingsTheme\":\"Light\",\"CompactWidth\":280,\"Language\":\"zh-CN\"}\n";
    const std::string origPrefs = "{\"schema\":3,\"dark\":false}\n";
    const std::string origClip =
        "[{\"id\":\"old-1\",\"text\":\"original clipboard\",\"pinned\":true}]\n";
    writeAll(dir / "settings.json", origSettings);
    writeAll(dir / "preferences.json", origPrefs);
    writeAll(dir / "clipboard_history.json", origClip);

    // Prepare a valid new backup with settings + preferences + clipboard + image
    auto srcDir = makeTempDir("tx_src");
    writeAll(srcDir / "settings.json",
             R"({"SettingsTheme":"Dark","CompactWidth":360,"Language":"en-US"})");
    writeAll(srcDir / "preferences.json", R"({"schema":3,"dark":true})");
    writeAll(srcDir / "clipboard_history.json",
             R"([{"id":"new-1","text":"new clipboard","pinned":false}])");
    const std::string newPng("\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDRnew_png", 24);
    writeAll(srcDir / "clipboard_images" / "new_shot.png", newPng);

    ExportOptions opts;
    opts.includeClipboard = true;
    opts.includeClipboardImages = true;
    auto exp = exportConfigBackupWithOptions(srcDir, {}, nullptr, opts);
    CHECK(exp.success, "9. source export succeeds");

    // 9a. Injected mid-transaction crash after writing settings.json (index 1 = preferences.json)
    auto failedImp = importConfigBackupBytes(dir, exp.json, /*failAfterFileIndex=*/1);
    CHECK(!failedImp.success && failedImp.transactionRolledBack,
          "9a. mid-transaction failure triggers immediate rollback");
    CHECK(readAll(dir / "settings.json") == origSettings,
          "9a. settings.json rolled back byte-identically");
    CHECK(readAll(dir / "preferences.json") == origPrefs,
          "9a. preferences.json preserved byte-identically");
    CHECK(readAll(dir / "clipboard_history.json") == origClip,
          "9a. clipboard_history.json preserved byte-identically");
    CHECK(!fs::exists(dir / "clipboard_images" / "new_shot.png"),
          "9a. partial new image not left behind");
    CHECK(!fs::exists(dir / std::string(kMigrationJournalFileName)),
          "9a. journal cleaned up after rollback");

    // 9b. Simulate hard process kill mid-commit: leave committing journal, .bak files,
    //     staging dir (with matching SHA-256 hashes), corrupted settings.json, and partial new image on disk
    const std::string stage0 = "{\"SettingsTheme\":\"Dark\"}";
    const std::string stage1 = "[{\"id\":\"new-1\",\"text\":\"new\"}]";
    writeAll(dir / std::string(kMigrationBackupDirName) / "bak-0.bak",
             origSettings);
    writeAll(dir / std::string(kMigrationBackupDirName) / "bak-1.bak",
             origClip);
    writeAll(dir / std::string(kMigrationStagingDirName) / "stage-0.bin",
             stage0);
    writeAll(dir / std::string(kMigrationStagingDirName) / "stage-1.bin",
             stage1);
    writeAll(dir / std::string(kMigrationStagingDirName) / "stage-2.bin",
             newPng);
    writeAll(dir / "settings.json", "{\"corrupted_half_write\":");
    writeAll(dir / "clipboard_history.json", "[{\"corrupted\":");
    writeAll(dir / "clipboard_images" / "orphan_partial.png", newPng);
    writeAll(
        dir / std::string(kMigrationJournalFileName),
        std::string(R"({
      "version": 1,
      "state": "committing",
      "startedAt": "2026-12-21T00:00:00Z",
      "files": [
        {"relativePath": "settings.json", "existedBefore": true, "backupName": "bak-0.bak", "backupSha256": ")") +
            sha256Hex(origSettings) +
            R"(", "stagingName": "stage-0.bin", "stagingSha256": ")" +
            sha256Hex(stage0) + R"("},
        {"relativePath": "clipboard_history.json", "existedBefore": true, "backupName": "bak-1.bak", "backupSha256": ")" +
            sha256Hex(origClip) +
            R"(", "stagingName": "stage-1.bin", "stagingSha256": ")" +
            sha256Hex(stage1) + R"("},
        {"relativePath": "clipboard_images/orphan_partial.png", "existedBefore": false, "backupName": "", "backupSha256": "", "stagingName": "stage-2.bin", "stagingSha256": ")" +
            sha256Hex(newPng) + R"("}
      ]
    })");

    auto rec = recoverPendingBackupTransaction(dir);
    CHECK(rec.hadPendingTransaction && rec.recovered,
          "9b. startup recovery detected and rolled back pending journal");
    CHECK(rec.restoredFiles.size() == 2, "9b. 2 original files restored");
    CHECK(rec.removedPartialFiles.size() == 1,
          "9b. 1 partial new file removed");
    CHECK(readAll(dir / "settings.json") == origSettings,
          "9b. settings.json restored from .bak");
    CHECK(readAll(dir / "clipboard_history.json") == origClip,
          "9b. clipboard_history.json restored from .bak");
    CHECK(!fs::exists(dir / "clipboard_images" / "orphan_partial.png"),
          "9b. orphan partial image removed");
    CHECK(!fs::exists(dir / std::string(kMigrationJournalFileName)) &&
              !fs::exists(dir / std::string(kMigrationStagingDirName)) &&
              !fs::exists(dir / std::string(kMigrationBackupDirName)),
          "9b. all transaction markers cleaned up");

    fs::remove_all(srcDir);
    fs::remove_all(dir);
  }

  // 10. Post-import re-enter credential checklist accuracy
  {
    auto srcDir = makeTempDir("hints_src");
    auto dstDir = makeTempDir("hints_dst");
    writeAll(srcDir / "settings.json", R"({
      "SettingsTheme": "Dark",
      "MailExtensionEnabled": true,
      "mailAuthCode": "secret-mail-code",
      "AiQuotaMonitor": {"enabled": true, "claude": true},
      "AiQuotaSources": [{"id":"r1","name":"MyRelay","provider":"openai","enabled":true,"apiKey":"sk-relay-999"}]
    })");
    auto exp = exportConfigBackup(srcDir);
    CHECK(exp.success, "10. export succeeds");
    auto imp = importConfigBackupBytes(dstDir, exp.json);
    CHECK(imp.success, "10. import succeeds");
    bool hasMail = false, hasAi = false, hasApi = false;
    for (const auto &h : imp.reenterCredentials) {
      if (h.id == "mail_auth_code")
        hasMail = true;
      if (h.id == "ai_quota_credentials")
        hasAi = true;
      if (h.id == "third_party_api_key")
        hasApi = true;
      CHECK(!h.titleZh.empty() && !h.locationZh.empty() && !h.reasonZh.empty(),
            "10. credential hint has complete Chinese metadata");
    }
    CHECK(hasMail && hasAi && hasApi,
          "10. import returned mail, AI quota, and API key re-entry hints");
    fs::remove_all(srcDir);
    fs::remove_all(dstDir);
  }

  // 11. 规范化 JSON（&<>、大浮点 1000000.5）与严格 Base64 填充位校验
  {
    fs::path dir = makeTempDir("canonical_b64");
    writeAll(
        dir / "settings.json",
        R"({"SettingsTheme":"Dark","CustomNote":"a&b<c>d 🚀","LargeFloat":1000000.5,"SmallFloat":0.000001,"TinyFloat":0.0000001,"CompactWidth":300})");
    ExportOptions opts;
    ExportResult exp = exportConfigBackupWithOptions(dir, {}, nullptr, opts);
    CHECK(exp.success, "11. export with &<> and 1000000.5 succeeded");
    CHECK(exp.json.find("a&b<c>d") != std::string::npos,
          "11. exported JSON preserves raw &<> without HTML escaping");
    CHECK(exp.json.find("\\u0026") == std::string::npos &&
              exp.json.find("\\u003c") == std::string::npos,
          "11. exported JSON has no \\u0026/\\u003c escapes");
    CHECK(exp.json.find("1000000.5") != std::string::npos,
          "11. exported JSON preserves 1000000.5 without scientific notation");

    // 共享黄金向量规范化序列化验证
    JsonValue golden;
    CHECK(parseJsonStrict(
              R"({"note":"a&b<c>d","big":1000000.5,"small":0.000001,"tiny":0.0000001,"zero":-0.0})",
              golden),
          "11. parse golden vector");
    CHECK(serializeCanonicalJson(golden) ==
              R"({"big":1000000.5,"note":"a&b<c>d","small":0.000001,"tiny":1e-7,"zero":0})",
          "11. canonical JSON matches cross-language golden vector");

    BackupBundle bundle;
    BackupError err;
    CHECK(validateBackupBytes(exp.json, bundle, err),
          "11. round-trip validateBackupBytes succeeded");

    // 严格 RFC 4648 §3.5 Base64 校验：非零尾随填充位 AB== / AAB= 必须被拒绝
    std::string decoded;
    CHECK(!base64DecodeStrict("AB==", decoded),
          "11. base64DecodeStrict rejects non-zero trailing bits AB==");
    CHECK(!base64DecodeStrict("AAB=", decoded),
          "11. base64DecodeStrict rejects non-zero trailing bits AAB=");
    CHECK(base64DecodeStrict("AA==", decoded) && decoded.size() == 1 &&
              decoded[0] == '\0',
          "11. base64DecodeStrict accepts canonical AA==");
    CHECK(base64DecodeStrict("AAA=", decoded) && decoded.size() == 2 &&
              decoded[0] == '\0' && decoded[1] == '\0',
          "11. base64DecodeStrict accepts canonical AAA=");

    fs::remove_all(dir);
  }

  // 12. DLP 深度检测：剪贴板自由文本与普通字段中的内联凭据必须被过滤
  {
    fs::path dir = makeTempDir("dlp_free_text");
    writeAll(
        dir / "settings.json",
        std::string(R"({
          "SettingsTheme": "Dark",
          "Note1": "password=Hunter2!",
          "Note2": "Authorization: Basic dXNlcjpwYXNz",
          "Note3": "Authorization: Bearer eyJhbGciOiJIUzI1NiJ9.payload.sig",
          "Note4": "Cookie: sid=abc123456789",
          "Note5": "https://example.com/cb?access_token=topsecret123",
          "Note6": "OPENAI_API_KEY=sk-proj-abc1234567890",
          "CustomColonPwd": "password: ColonHunter2!",
          "CustomColonApi": "api_key: plain-api-secret-123",
          "CustomHyphenColon": "x-api-key: sk-xxx",
          "CustomDotSecretEq": "api.secret=\"top\"",
          "CustomHyphenEq": "x-api-key=hyphen-eq-secret-999",
          "CustomDotQuote": "db.password: \"dot-quoted-pass\"",
          "CustomQuotedKey": "\"client-secret\": 'quoted-client-sec'",
          "CustomCamelCombo": "const accessToken = \"camel-access-T1\"; clientSecret: \"camel-client-T2\"; refreshToken=camel-refresh-T3; secretValue=sec-P5",
          "CustomCamelAccess": "const accessToken = \"camel-access-single\"",
          "CustomCamelClientSec": "clientSecret: \"camel-client-single\"",
          "CustomCamelRefresh": "refreshToken=camel-refresh-single",
          "CustomCamelSecVal": "secretValue=sec-single-P5",
          "CustomCamelApiKey": "apiKey: \"camel-apikey-123\"",
          "CustomPascalApiKey": "APIKey = \"pascal-apikey-456\"",
          "CustomCamelAuthTok": "authToken: 'camel-authtok-789'",
          "CustomCamelSessTok": "sessionToken=camel-sesstok-111",
          "CustomCamelPrivKey": "privateKey: \"camel-privkey-222\"",
          "CustomCamelUserPwd": "userPassword = \"camel-userpwd-333\"",
          "CustomCamelDbCred": "dbCredential: \"camel-dbcred-444\"",
          "CustomCamelBearer": "bearerToken=camel-bearer-555",
          "CustomCamelCsrf": "csrfToken: \"camel-csrf-666\"",
          "CustomCamelPassphrase": "sshPassphrase = \"camel-passphrase-777\"",
          "CustomPascalOAuth": "OAuthToken: \"pascal-oauth-888\"",
          "CustomDerivedApiKeyHash": "apiKeyHash = \"drv-apikey-hash-1\"",
          "CustomDerivedApiKeyVal": "apiKeyValue: \"drv-apikey-val-2\"",
          "CustomDerivedApiKeyEnc": "apiKeyEncoded=drv-apikey-enc-3",
          "CustomDerivedApiKeyB64": "apiKeyB64: \"drv-apikey-b64-4\"",
          "CustomDerivedApiKeyRaw": "APIKeyRaw = \"drv-apikey-raw-5\"",
          "CustomDerivedApiKeySnake": "api_key_value=drv-apikey-snake-6",
          "CustomDerivedApiKeyUpper": "API_KEY_HASH=drv-apikey-upper-7",
          "CustomDerivedPrivKeyVal": "privateKeyValue: \"drv-priv-val-8\"",
          "CustomDerivedPrivKeyHash": "privateKeyHash=drv-priv-hash-9",
          "CustomDerivedSignKeyVal": "signingKeyValue: \"drv-sign-val-10\"",
          "CustomDerivedEncKeyVal": "encryptionKeyValue: \"drv-enc-val-11\"",
          "CustomDerivedAccKeyVal": "accessKeyValue: \"drv-acc-val-12\"",
          "CustomEscJsonAccess": "{\\\"accessToken\\\":\\\"esc-json-access-1\\\"}",
          "CustomEscJsonSecret": "{\\\"clientSecret\\\":\\\"esc-json-secret-2\\\"}",
          "CustomEscJsonRefresh": "{\\\"refreshToken\\\":\\\"esc-json-refresh-3\\\"}",
          "CustomEscQuoteDq": "accessToken = \"a\\\"MARK_DQ_ESC_4\"",
          "CustomEscQuoteSq": "accessToken = 'a\\'MARK_SQ_ESC_5'",
          "CustomVerAccess": "accessTokenV2 = \"ver-access-v2\"",
          "CustomVerRefresh": "refreshToken_v2: \"ver-refresh-v2\"",
          "CustomVerId": "idTokenV1=ver-id-v1",
          "CustomVerClientSec": "clientSecretV2: \"ver-clientsec-v2\"",
          "CustomVerApiKey": "apiKeyV2 = \"ver-apikey-v2\"",
          "CustomVerSecVal": "secretValueV2=ver-secval-v2",
          "CustomVerPwdHash": "passwordHashV2: \"ver-pwdhash-v2\"",
          "CustomVerGetPwd": "getUserPasswordV2 = \"ver-getpwd-v2\"",
          "CustomRootAuthVal": "authValue: \"root-auth-val\"",
          "CustomRootSessVal": "sessionValue=root-sess-val",
          "CustomRootPassHash": "passHash: \"root-pass-hash\"",
          "CustomUnsepSecVal": "secretvalue=unsep-sec-val",
          "CustomUnsepPwdHash": "passwordhash=unsep-pwd-hash",
          "CustomOpOrAssign": "accessToken ||= \"op-or-assign-sec\"",
          "CustomOpPlusAssign": "accessToken += \"op-plus-assign-sec\"",
          "CustomVtSpace": "accessToken=a\u000bMARK_VT_SECRET_8",
          "CustomFfSpace": "accessToken=a\u000cMARK_FF_SECRET_9",
          "CustomWeakBasicAuthReal": "basicAuth=b64RealBasicCred99",
          "CustomWeakUserSessReal": "userSession=sess_real_secret",
          "CustomR5Chained1": "tokenValueHash=r5-chain-1",
          "CustomR5Chained2": "secretValueEncoded=r5-chain-2",
          "CustomR5Chained3": "secretValueBase64=r5-chain-3",
          "CustomR5Chained4": "passwordHashValue=r5-chain-4",
          "CustomR5Chained5": "passwordHashEncoded=r5-chain-5",
          "CustomR5Chained6": "accessTokenValueHash=r5-chain-6",
          "CustomR5Chained7": "apiKeyHashValue=r5-chain-7",
          "CustomR5Chained8": "apiKeyValueEncoded=r5-chain-8",
          "CustomR5Chained9": "apiKeyBase64Encoded=r5-chain-9",
          "CustomR5Chained10": "privateKeyHashValue=r5-chain-10",
          "CustomR5Chained11": "authValueEncoded=r5-chain-11",
          "CustomR5Chained12": "sessionValueHash=r5-chain-12",
          "CustomR5Chained13": "passHashValue=r5-chain-13",
          "CustomR5Chained14": "authorizationHeaderValue=r5-chain-14",
          "CustomR5Chained15": "cookieValueEncoded=r5-chain-15",
          "CustomR5Chained16": "secretvaluehash=r5-chain-16",
          "CustomR5Chained17": "apikeyValueHash=r5-chain-17",
          "CustomR5Weak1": "activeSession=\"s:opaque-r5-w1\"",
          "CustomR5Weak2": "currentSession=\"s:opaque-r5-w2\"",
          "CustomR5Weak3": "lastSession=\"s:opaque-r5-w3\"",
          "CustomR5Weak4": "newSession=\"s:opaque-r5-w4\"",
          "CustomR5Weak5": "enableAuth=\"s:opaque-r5-w5\"",
          "CustomR5Weak6": "useAuth=\"s:opaque-r5-w6\"",
          "CustomR5Weak7": "autoAuth=\"s:opaque-r5-w7\"",
          "CustomR5Weak8": "requireAuth=\"s:opaque-r5-w8\"",
          "CustomR5Weak9": "hasSession=\"s:opaque-r5-w9\"",
          "CustomR5Weak10": "isAuth=\"s:opaque-r5-w10\"",
          "CustomR5StrongStatus": "password=required; apiKey=default; accessToken=always; basicAuthValue=optional; userSessionValue=prompt",
          "CustomR5Ver1": "accessTokenVersion2=r5-ver-1",
          "CustomR5Ver2": "accessTokenVer2=r5-ver-2",
          "CustomR5Ver3": "accessTokenRev2=r5-ver-3",
          "CustomR5Ver4": "accessTokenV2_0=r5-ver-4",
          "CustomR5Ver5": "apiKeyVersion2Hash=r5-ver-5",
          "CustomR5Ver6": "accessTokenV2.0=r5-ver-dot",
          "CustomR5BacktickEsc": "accessToken = `a\\`MARK_BT_ESC_R5`",
          "CustomR5Vocab1": "apiKeyEncrypted=r5-voc-1",
          "CustomR5Vocab2": "privateKeyEncrypted=r5-voc-2",
          "CustomR5Vocab3": "secretValueEncrypted=r5-voc-3",
          "CustomR5Vocab4": "tokenEncrypted=r5-voc-4",
          "CustomR5Vocab5": "apiKeyCiphertext=r5-voc-5",
          "CustomR5Vocab6": "passwordHashProtected=r5-voc-6",
          "CustomR5Vocab7": "authorizationCode=r5-voc-7",
          "CustomR5Vocab8": "authorizationCodeValue=r5-voc-8",
          "CustomR5Vocab9": "verificationCode=r5-voc-9",
          "CustomR5Vocab10": "apiKeys=r5-voc-10",
          "CustomR5Vocab11": "secrets=r5-voc-11",
          "CustomR5Vocab12": "tokens=r5-voc-12",
          "CustomR5Vocab13": "passcode=r5-voc-13",
          "CustomR5Vocab14": "bearerJwt=r5-voc-14",
          "CustomR5Vocab15": "bearerjwt=r5-voc-15",
          "CustomR5Vocab16": "apiKeySealed=r5-voc-16",
          "CustomR5Vocab17": "privateKeyWrapped=r5-voc-17",
          "CustomR5Vocab18": "tokenHmac=r5-voc-18",
          "CustomR5Vocab19": "secretSignature=r5-voc-19",
          "CustomR5Vocab20": "apiKeySig=r5-voc-20",
          "CustomR5Vocab21": "passphrases=r5-voc-21",
          "CustomR5Vocab22": "apikeyvaluehash=r5-voc-22; authorizationheadervalue=r5-voc-23; secretvaluesealed=r5-voc-24",
          "CustomR5Op1": "accessToken -= \"r5-op-minus\"",
          "CustomR5Op2": "accessToken *= \"r5-op-mul\"",
          "CustomR5Op3": "accessToken <<= \"r5-op-shl\"",
          "CustomR5Op4": "accessToken %= \"r5-op-mod\"",
          "CustomR6Metric1": "maxSession=\"s:opaque-r6-m1\"",
          "CustomR6Metric2": "maxAuth=\"opaque-r6-m2\"",
          "CustomR6Metric3": "totalSession:\"s:opaque-r6-m3\"",
          "CustomR6Metric4": "maxActiveSession=\"s:opaque-r6-m4\"",
          "CustomR6Metric5": "totalUserSession=\"s:opaque-r6-m5\"",
          "CustomR6Metric6": "tokens=\"opaque-r6-tok-list\"",
          "CustomR6Metric7": "maxTokens=\"s:opaque-r6-mt1\"",
          "CustomR6Metric8": "totalTokens=\"opaque-r6-mt2\"",
          "CustomR6Metric9": "maxSessions=\"s:opaque-r6-ms1\"",
          "CustomR6Metric10": "maxConcurrentSessions=\"s:opaque-r6-ms2\"",
          "CustomR6Metric11": "timeoutSession=\"opaque-r6-ts1\"",
          "CustomR6Metric12": "retryAuth=\"opaque-r6-ra1\"",
          "CustomR6ProtPayload": "passwordProtected=\"enc:r6-prot-payload\"",
          "CustomR6Carrier1": "apiKeyDecrypted=r6-dec-1",
          "CustomR6Carrier2": "secretValueDecrypted=r6-dec-2",
          "CustomR6Carrier3": "passwordDecrypted=r6-dec-3",
          "CustomR6Carrier4": "tokenDecrypted=r6-dec-4",
          "CustomR6Carrier5": "apiKeyDecoded=r6-dec-5",
          "CustomR6Carrier6": "tokenDecoded=r6-dec-6",
          "CustomR6Carrier7": "secretValueUnmasked=r6-unm-1",
          "CustomR6Carrier8": "passwordUnmasked=r6-unm-2",
          "CustomR6Carrier9": "secretValueSerialized=r6-ser-1",
          "CustomR6Carrier10": "passwordHashSalted=r6-salt-1",
          "CustomR6Carrier11": "secretValueDeserialized=r6-deser-1",
        )" R"(
          "CustomR6Carrier12": "passwordHashUnsalted=r6-unsalt-1",
          "CustomR6Carrier13": "apiKeyUnsealed=r6-unseal-1",
          "CustomR6Carrier14": "privateKeyUnwrapped=r6-unwrap-1",
          "CustomR6Carrier15": "passwordUnprotected=r6-unprot-1",
        )") + R"(
          "CustomR6Carrier16": "apiKeyCleartext=r6-clear-1",
          "CustomR6Carrier17": "secretBodies=r6-bodies-1",
          "CustomR6Carrier18": "apiKeyExported=r6-exp-1",
          "CustomR6Carrier19": "passwordDumped=r6-dump-1",
          "CustomR6Plural1": "secretValues=r6-plu-1",
          "CustomR6Plural2": "passwordHashes=r6-plu-2",
          "CustomR6Plural3": "apiKeyValues=r6-plu-3",
          "CustomR6Plural4": "tokenValues=r6-plu-4",
          "CustomR6Code1": "backupCode=r6-code-1",
          "CustomR6Code2": "backupCodes=r6-code-2",
          "CustomR6Code3": "resetCode=r6-code-3",
          "CustomR6Code4": "confirmationCode=r6-code-4",
          "CustomR6Code5": "inviteCode=r6-code-5",
          "CustomR6Code6": "activationCode=r6-code-6",
          "CustomR6Code7": "unlockCode=r6-code-7",
          "CustomR6Code8": "challengeCode=r6-code-8",
          "CustomR6Code9": "oneTimeCode=r6-code-9",
          "CustomR6Code10": "twoFactorCode=r6-code-10",
          "CustomR6Code11": "2faCode=r6-code-11",
          "CustomR6Code12": "backupcode=r6-code-12",
          "CustomR6Code13": "resetcodes=r6-code-13",
          "CustomR6Code14": "onetimecodes=r6-code-14",
          "CustomR6Ver1": "accessTokenRelease2=r6-ver-rel2",
          "CustomR6Ver2": "accessTokenBuild7=r6-ver-bld7",
          "CustomR6Ver3": "accessTokenV2Beta=r6-ver-v2beta",
          "CustomR6Ver4": "accessTokenVer2Final=r6-ver-v2fin",
          "CustomR6Ver5": "accessTokenVersion2Patch1=r6-ver-v2p1",
          "CustomR6Ver6": "accessToken_v2beta1=r6-ver-g1",
          "CustomR6Ver7": "accessToken_ver2final=r6-ver-g2",
          "CustomR6Ver8": "accessToken_version2patch1=r6-ver-g3",
          "CustomR6Ver9": "accessToken_v2_0_rc1=r6-ver-g4",
          "CustomR6Ver10": "accessToken_v2.0-beta.1=r6-ver-g5",
          "CustomR6Ver11": "accessTokenBld7=r6-ver-g6",
          "CustomR6Ver12": "accessTokenStable2=r6-ver-g7",
          "CustomR7TokMetric1": "minToken=\"s:opaque-r7-mint1\"",
          "CustomR7TokMetric2": "maxCookies=\"s:opaque-r7-mc1\"",
          "CustomR7TokMetric3": "policyToken=\"s:opaque-r7-pt1\"",
          "CustomR7TokMetric4": "policyTokens=\"s:opaque-r7-pt2\"",
          "CustomR7TokMetric5": "totalCookies=\"s:opaque-r7-tc1\"",
          "CustomR7TokMetric6": "budgetToken=\"s:opaque-r7-bt1\"",
          "CustomR7TokMetric7": "maxTokenValue=\"s:opaque-r7-mtv1\"",
          "CustomR7TokMetric8": "maxCookieValue=\"s:opaque-r7-mcv1\"",
          "CustomR7TokMetric9": "maxTokenValueHash=\"s:opaque-r7-mtvh1\"",
          "CustomR7TokMetric10": "cookies=\"s:opaque-r7-cks1\"",
          "CustomR7TokMetric11": "policyCookie=\"s:opaque-r7-pc1\"",
          "CustomR7TokMetric12": "policyCookies=\"s:opaque-r7-pcs1\"",
          "CustomR7TokMetric13": "cookiePolicy=\"s:opaque-r7-cp1\"",
          "CustomR7TokMetric14": "cookiePolicyValue=\"s:opaque-r7-cpv1\"",
          "CustomR7Payload1": "passwordHmac=r7-hmac-secret",
          "CustomR7Payload2": "apiKeySerialized=r7-ser-secret",
          "CustomR7Payload3": "apiKeyEncoded=r7-enc-secret",
          "CustomR7Payload4": "apiKeyCiphertext=\"opaque-ct-r7-1\"",
          "CustomR7Payload5": "tokenDecrypted=\"tok-live-r7-1\"",
          "CustomR7Payload6": "secretValueUnmasked=\"sec-unm-r7-1\"",
          "CustomR7Payload7": "passwordHash=\"sha256-r7-real\"",
          "CustomR7Payload8": "tokenDigest=\"dig-r7-real\"",
          "CustomR7PluralPayload1": "apiKeyCiphertexts=\"enc:r7-plural-ct-1\"",
          "CustomR7PluralPayload2": "passwordHmacs=\"s:opaque-r7-plural-hmac\"",
          "CustomR7PluralPayload3": "tokenSignatures=\"s:opaque-r7-plural-sig\"",
          "CustomR7PluralPayload4": "tokenSigs=\"s:opaque-r7-plural-sigs\"",
          "CustomR7PluralPayload5": "apiKeyCiphers=\"enc:r7-plural-cipher-1\"",
          "CustomR7StrictCore1": "password=true",
          "CustomR7StrictCore2": "apiKey=false",
          "CustomR7StrictCore3": "secret=true",
          "CustomR7StrictCore4": "accessToken=false",
          "CustomR7StrictPin1": "pinCode=123456",
          "CustomR7StrictPin2": "otpCode=654321",
          "CustomR7BadNum1": "maxSession=\"1__000\"",
          "CustomR7BadNum2": "maxSession=\"1_.5\"",
          "CustomR7BadNum3": "maxSession=\"_1000\"",
          "CustomR7BadNum4": "maxSession=\"0x123456789\"",
          "CustomR7BadNum5": "maxSession=\"123456789012345678901\"",
          "CustomR8Payload1": "apiKeyCleartext=\"real-plain-secret-r8\"",
          "CustomR8Payload2": "passwordPlaintext=\"real-pt-secret-r8\"",
          "CustomR8Payload3": "apiKeyClear=\"real-clr-secret-r8\"",
          "CustomR8Payload4": "secretBodies=\"s:opaque-r8-bodies\"",
          "CustomR8Payload5": "apiKeyValue=\"real-val-secret-r8\"",
          "CustomR8Payload6": "secretValue=\"real-sval-secret-r8\"",
          "CustomR8NonBoolVal1": "apiKeyCleartext=active",
          "CustomR8NonBoolVal2": "secretBodies=enabled",
          "CustomR8StrongStatus1": "password=kerberos",
          "CustomR8StrongStatus2": "apiKey=ntlm",
          "CustomR8StrongStatus3": "secret=authenticating",
          "CustomR8StrongStatus4": "accessToken=negotiate",
          "CustomR8BadNum1": "maxSession=\"0x0123456789abcdef\"",
          "CustomR8BadNum2": "maxSession=\"0b10101010101010101\"",
          "CustomR8BadNum3": "maxSession=\"0b2\"",
          "CustomR8BadNum4": "maxSession=\"0o8\"",
          "CustomR8BadNum5": "maxSession=\"0o777777777777\"",
          "CustomR8BadNum6": "maxSession=\"0x10%\"",
          "CustomR8BadNum7": "maxSession=\"1,00\"",
          "CustomR8BadNum8": "maxSession=\"1,,000\"",
          "CustomR8BadNum9": "maxSession=\",100\"",
          "CustomR8BadNum10": "maxSession=\"1,0000\"",
          "CustomR8BadNum11": "maxSession=\"1_000,000\"",
          "CustomR8BadNum12": "maxSession=\"50%%\"",
          "CustomR8BadNum13": "maxSession=\"1e+\"",
          "CustomR8BadNum14": "maxSession=\"--1\"",
          "CustomR8BadNum15": "maxSession=\"1.2.3\"",
          "CustomR8Payload7": "apiKeyRaw=\"r8-raw-secret-99\"",
          "CustomR8Payload8": "tokenHex=\"a1b2c3d4e5f60718\"",
          "CustomR8Payload9": "passwordBase64=\"c2VjcmV0X2I2NF9yOA==\"",
          "CustomR8StrongStatus5": "password=pausing",
          "CustomR8StrongStatus6": "apiKey=authorizing",
          "CustomR10BadHexEd1": "passwordHash=deadbeed",
          "CustomR10BadHexEd2": "apiKeyEncrypted=feedfeed",
          "CustomR10BadMixedCase": "userSession=aBcDeFing",
          "CustomR10BadMixedCase2": "loginSession=AbCdEfGhIng",
          "CustomR10BadMixedCase3": "userSession=MySecretIng",
          "CustomR10BadGibberish": "userSession=xkcdqwrtying",
          "CustomR10BadNoVowel": "loginSession=xqzpting",
          "CustomR10BadTooLong": "userSession=verylongopaqueprocessing",
          "CustomR10BadSecretStem": "userSession=mysecreted",
          "CustomR10BadPassStem": "userSession=passwording",
          "CustomR10BadTokenStem": "loginSession=tokening",
          "CustomR10BadSecStem2": "userSession=secreting",
          "CustomR10BadApiKeyStem": "loginSession=apikeying",
          "CustomR10BadCookieStem": "userSession=cookieing",
          "CustomR10BadCipherStem": "loginSession=ciphering",
          "CustomR10BadNonIng1": "userSession=mysecretpass",
          "CustomR10BadNonIng2": "loginSession=huntertwo",
          "CustomR10BadDigitIng": "userSession=saving123",
          "CustomR10BadSepIng": "userSession=saving-MARK1",
          "CustomR10BadSepIng2": "loginSession=s:opaque-saving",
          "CustomR10BadSepIng3": "adminSession=tok_fetching_99",
          "CustomR10StrongSaving": "password=saving",
          "CustomR10StrongPub": "apiKey=publishing",
          "CustomR10StrongFetch": "accessToken=fetching",
          "CustomR10CarrierSaving": "apiKeyCleartext=saving",
          "CustomR10CarrierUpload": "passwordRaw=uploading",
          "x-custom-key": "should-be-stripped-by-key-name",
          "SafeNote": "Hello DotIsle!",
          "SafeKeyVal": "key=123; value: \"ok\"; Policy: allow",
          "SafeUiProps": "displayName: \"DotIsle\"; hotkey = \"Ctrl+K\"; shortcutKey: \"Ctrl+Shift+P\"; themeColor: \"#112233\"",
          "SafeMetrics": "tokenCount: 4096; maxTokens: 2048; primaryKey: \"user_id\"",
          "SafeRound4Fp": "maxTokenValue: 4096; maxTokenValueHash: 4096; tokenCountValue: 128; totalTokenValue: 8192; cookiePolicyValue: \"strict\"; basicAuth=enabled; userSession=active; credentialId: \"cred-ref-001\"",
          "SafeRound5Status": "userSession=required; proxyAuth: optional; loginSession=prompt; basicAuth=default; userAuth=inherit; serverAuth=always; adminSession=never; enableAuth=true; useAuth=false; autoAuth=auto; requireAuth=required; hasSession=false; isAuth=false; activeSession=none; currentSession=null; lastSession=inactive; newSession=disabled; maxSession=100; guestSession=guest; anonAuth=anonymous; emptySession=empty; laxAuth=lax; readySession=ready; openSession=open; sessionTimeout: 3600; maxSessions: 10; authRetries: 3",
          "SafeRound6DerivedFlags": "passwordProtected=true; passwordProtected=false; passwordEncrypted=true; apiKeyEncrypted=false; secretProtected=yes; secretEncrypted=false; sessionProtected=true; sessionEncrypted=false; tokenEncrypted=true; passwordHashed=true; tokenSigned=false; secretMasked=true; apiKeyEncoded=false",
          "SafeRound6MetricsStatus": "maxActiveSession=100; totalActiveSession=200; totalUserSession=300; maxConcurrentSessions=50; maxSession=3.5; timeoutSession=30; retryAuth=3; sessions=10; tokens=100; userSession=valid; basicAuth=automatic; proxyAuth=custom; userAuth=basic; serverAuth=remote; loginSession=static; adminSession=dynamic; guestSession=readonly; totalSession=infinite",
          "SafeRound7Flags": "apiKeyEncoded=true; apiKeyEncoded=false; tokenEncoded=true; apiKeyDecoded=true; tokenDecrypted=false; secretValueUnmasked=false; passwordUnmasked=true; apiKeySerialized=true; apiKeyCiphertext=false; passwordHmac=true; passwordHash=true; apiKeyDigest=false; tokenSignatures=true; tokenSignatures=false; tokenSigs=true; apiKeyCiphers=false; passwordHmacs=true",
          "SafeRound7NumStatus": "maxSession=\"1e3\"; maxSession=\"1E3\"; maxActiveSession=\"2.5e3\"; maxSession=\"2.5e-3\"; maxSession=\"1e+6\"; maxSession=\".5e2\"; maxSession=\"1.e3\"; tokens=\"1e3\"; maxSession=\"1_000\"; maxSession=\"1_000_000\"; maxSession=\"1_000.5\"; maxSession=\"1_000e3\"; maxSession=1700000000000; maxSession=\".5\"; maxSession=\"-.5\"; maxSession=\"+.5\"; maxSession=\"1.\"; maxSession=\"-1.\"; maxSession=\"+1.\"; maxSession=\"10.\"; policyToken=\"strict\"; policyCookies=\"lax\"; maxCookies=50; totalCookies=10; budgetToken=500; minToken=1; maxCookieValue=512; cookies=12; userSession=revoked; basicAuth=allowed; loginSession=completed; proxyAuth=trusted; adminSession=locked; userAuth=forbidden; serverAuth=rejected; userSession=unapproved; basicAuth=prohibited; proxyAuth=exempt; loginSession=bypassed; adminSession=current; userAuth=cleared; serverAuth=reset; activeSession=busy",
          "SafeRound8ValueCarrierFlags": "apiKeyCleartext=false; passwordPlaintext=false; apiKeyClear=false; secretBodies=false; apiKeyValue=false; secretValue=true; apiKeyCiphertexts=false; passwordCiphers=true; passwordHmacs=true; apiKeySignatures=false; tokenSigs=false; tokenPayload=yes; secretData=off; apiKeyRaw=false; passwordRaw=false; passwordPlain=false; apiKeyHex=false; tokenHex=true; passwordBase64=false; apiKeyB64=false; apiKeyText=false; passwordString=false; apiKeyBytes=false",
          "SafeRound8Numbers": "maxSession=\"0x10\"; maxSession=\"0xFF\"; maxSession=\"0x1000\"; maxSession=\"0xdead_beef\"; maxSession=\"0b1010\"; maxSession=\"0b1111_0000\"; maxSession=\"0o755\"; maxSession=\"0o644\"; maxSession=\"1,000\"; maxSession=\"1,000,000\"; maxSession=\"1,000.5\"; maxSession=\"+1,000\"; maxSession=\"-1,000.25\"; tokens=\"50%\"; tokens=\"99.5%\"; tokens=\"100%\"; tokens=\".5%\"; tokens=\"1,000%\"; tokens=\"1e2%\"",
          "SafeRound8IngAuthStatus": "userSession=starting; userSession=stopping; userSession=pausing; userSession=resuming; userSession=restarting; userSession=retrying; userSession=updating; loginSession=authenticating; loginSession=authorizing; loginSession=verifying; adminSession=upgrading; userSession=connecting; activeSession=refreshing; loginSession=negotiating; proxyAuth=negotiate; userAuth=ntlm; basicAuth=digest; serverAuth=kerberos; proxyAuth=spnego; userAuth=oauth2; basicAuth=oidc; serverAuth=mtls; userAuth=webauthn; serverAuth=passkey; proxyAuth=azuread; userAuth=entra; basicAuth=mutual-tls; userSession=in_progress",
          "SafeRound10ParticipleStatus": "loginSession=pausing; loginSession=authorizing; userSession=saving; loginSession=fetching; adminSession=preparing; loginSession=installing; adminSession=restoring; loginSession=registering; userSession=uploading; adminSession=downloading; loginSession=publishing; userSession=Saving; loginSession=PUBLISHING; userSession=indexing; adminSession=archiving; loginSession=deploying; userSession=deploying; loginSession=bypassing; loginSession=Saved; adminSession=PUBLISHED",
          "SafeWordsFp": "author: \"alice\"; authority: \"local\"; keyboard: \"qwerty\"; monkey: \"patch\"; secretary: \"notes\"; tokenizer: \"bpe\"; releaseNotes: \"v2.0-beta.1\""
        })");
    writeAll(
        dir / "clipboard_history.json",
        R"([
          {"id":"s1","text":"Normal copied text"},
          {"id":"s2","text":"key=123; value: \"ok\"; Policy: allow"},
          {"id":"s3","text":"displayName: \"DotIsle\"; hotkey = \"Ctrl+K\"; shortcutKey: \"Ctrl+Shift+P\"; themeColor: \"#112233\"; tokenCount: 4096"},
          {"id":"s4","text":"maxTokenValue: 4096; tokenCountValue: 128; totalTokenValue: 8192; cookiePolicyValue: \"strict\"; basicAuth=enabled; userSession=active; credentialId: \"cred-ref-001\""},
          {"id":"s5","text":"userSession=required; proxyAuth: optional; loginSession=prompt; basicAuth=default; userAuth=inherit; serverAuth=always; adminSession=never"},
          {"id":"s6","text":"passwordProtected=true; apiKeyEncrypted=false; maxActiveSession=100; totalUserSession=300; tokens=100; userSession=valid; basicAuth=automatic; proxyAuth=custom"},
          {"id":"s7","text":"apiKeyEncoded=true; apiKeyCiphertext=false; passwordHmac=true; maxSession=\"1e3\"; maxSession=\"1_000\"; maxSession=1700000000000; maxSession=\"-.5\"; userSession=revoked; basicAuth=allowed; serverAuth=rejected"},
          {"id":"s8","text":"apiKeyCleartext=false; passwordPlaintext=false; apiKeyClear=false; secretBodies=false; apiKeyRaw=false; apiKeyHex=false; passwordBase64=false; maxSession=\"0x10\"; maxSession=\"0b1010\"; maxSession=\"1,000\"; tokens=\"50%\"; userSession=starting; userSession=pausing; loginSession=authenticating; loginSession=authorizing; proxyAuth=negotiate; userAuth=ntlm; basicAuth=digest; serverAuth=kerberos"},
          {"id":"s9","text":"loginSession=pausing; loginSession=authorizing; userSession=saving; loginSession=fetching; adminSession=preparing; loginSession=installing; adminSession=restoring; loginSession=registering; userSession=uploading; adminSession=downloading; loginSession=publishing; userSession=Saving; loginSession=PUBLISHING; userSession=indexing; adminSession=archiving; loginSession=deploying; loginSession=bypassing"},
          {"id":"l1","text":"login with password=Hunter2!"},
          {"id":"l2","text":"Authorization: Basic dXNlcjpwYXNz"},
          {"id":"l3","text":"Authorization: Bearer secret_token_xyz"},
          {"id":"l4","text":"Cookie: sid=deadbeef"},
          {"id":"l5","text":"https://x/cb?access_token=topsecret"},
          {"id":"l6","text":"OPENAI_API_KEY=sk-1234567890abcdef"},
          {"id":"l7","text":"password: Hunter2!"},
          {"id":"l8","text":"api_key: plain-api-secret-123"},
          {"id":"l9","text":"x-auth-token=hyphen-auth-tok-888"},
          {"id":"l10","text":"service.api-key: 'dot-hyphen-secret'"},
          {"id":"l11","text":"x-api-key: sk-xxx"},
          {"id":"l12","text":"api.secret=\"top\""},
          {"id":"l13","text":"const accessToken = \"camel-access-T1\"; clientSecret: \"camel-client-T2\"; refreshToken=camel-refresh-T3; secretValue=sec-P5"},
          {"id":"l14","text":"apiKey: \"clip-camel-apikey-123\""},
          {"id":"l15","text":"privateKey = \"clip-camel-privkey-222\""},
          {"id":"l16","text":"userPassword: \"clip-camel-userpwd-333\""},
          {"id":"l17","text":"dbCredential=clip-camel-dbcred-444"},
          {"id":"l18","text":"bearerToken: \"clip-camel-bearer-555\""},
          {"id":"l19","text":"csrfToken=clip-camel-csrf-666"},
          {"id":"l20","text":"passphrase: \"clip-passphrase-777\""},
          {"id":"l21","text":"apiKeyHash=clip-drv-apikey-hash; privateKeyValue: \"clip-drv-priv-val\""},
          {"id":"l22","text":"{\\\"accessToken\\\":\\\"clip-esc-json-tok\\\"}"},
          {"id":"l23","text":"accessToken = \"a\\\"CLIP_DQ_ESC\""},
          {"id":"l24","text":"accessTokenV2=clip-ver-tok-v2; passwordhash=clip-unsep-pwdhash"},
          {"id":"l25","text":"accessToken ||= \"clip-or-assign\"; accessToken += \"clip-plus-assign\""},
          {"id":"l26","text":"accessToken=a\u000bCLIP_VT_SECRET"},
          {"id":"l27","text":"accessToken=a\u000cCLIP_FF_SECRET"},
          {"id":"l28","text":"basicAuth=clipRealBasicCred88"},
          {"id":"l29","text":"userSession=clip_sess_real_secret"},
          {"id":"l30","text":"tokenValueHash=clip-r5-chain-1; secretvaluehash=clip-r5-chain-2"},
          {"id":"l31","text":"activeSession=\"s:opaque-clip-r5\"; enableAuth=\"s:opaque-clip-r5-auth\""},
          {"id":"l32","text":"accessTokenVersion2=clip-r5-ver2; accessTokenV2_0=clip-r5-v20; apiKeyVersion2Hash=clip-r5-v2h"},
          {"id":"l33","text":"accessToken = `a\\`CLIP_BT_ESC_R5`"},
          {"id":"l34","text":"apiKeyEncrypted=clip-r5-enc; authorizationCode=clip-r5-acode; passcode=clip-r5-pcode"},
          {"id":"l35","text":"accessToken -= \"clip-r5-minus\"; accessToken <<= \"clip-r5-shl\""},
          {"id":"l36","text":"maxSession=\"s:opaque-clip-r6-m1\"; maxAuth=\"opaque-clip-r6-m2\"; totalSession:\"s:opaque-clip-r6-m3\""},
          {"id":"l37","text":"apiKeyDecrypted=clip-r6-dec; secretValueUnmasked=clip-r6-unm; passwordHashSalted=clip-r6-salt"},
          {"id":"l38","text":"secretValues=clip-r6-plu; backupCodes=clip-r6-bcode; unlockCode=clip-r6-ucode"},
          {"id":"l39","text":"accessTokenRelease2=clip-r6-rel2; accessTokenV2Beta=clip-r6-v2beta; accessTokenVersion2Patch1=clip-r6-v2p1"},
          {"id":"l40","text":"maxTokens=\"s:opaque-clip-r7-mt\"; minToken=\"s:opaque-clip-r7-mint\"; maxCookies=\"s:opaque-clip-r7-mc\""},
          {"id":"l41","text":"policyToken=\"s:opaque-clip-r7-pt\"; policyTokens=\"s:opaque-clip-r7-pts\"; totalCookies=\"s:opaque-clip-r7-tc\"; budgetToken=\"s:opaque-clip-r7-bt\""},
          {"id":"l42","text":"maxTokenValue=\"s:opaque-clip-r7-mtv\"; maxCookieValue=\"s:opaque-clip-r7-mcv\""},
          {"id":"l43","text":"apiKeyCleartext=\"clip-r8-plain-secret\"; secretBodies=\"s:opaque-clip-r8-bodies\""},
          {"id":"l44","text":"maxSession=\"0x0123456789abcdef\"; password=kerberos"},
          {"id":"l45","text":"loginSession=AbCdEfGhIng; userSession=MySecretIng; userSession=saving123"},
          {"id":"l46","text":"loginSession=s:opaque-saving; adminSession=tok_fetching_99; userSession=verylongopaqueprocessing; loginSession=xqzpting"},
          {"id":"l47","text":"userSession=passwording; loginSession=tokening; userSession=mysecretpass; loginSession=huntertwo; password=saving; apiKey=authorizing; accessToken=fetching; apiKeyCleartext=saving; passwordRaw=uploading"}
        ])");
    ExportOptions opts;
    opts.includeClipboard = true;
    ExportResult exp = exportConfigBackupWithOptions(dir, {}, nullptr, opts);
    CHECK(exp.success, "12. DLP export succeeded");
    const std::vector<std::string> forbidden = {
        "Hunter2!",
        "ColonHunter2!",
        "plain-api-secret-123",
        "sk-xxx",
        "CustomDotSecretEq",
        "api.secret",
        "hyphen-eq-secret-999",
        "dot-quoted-pass",
        "quoted-client-sec",
        "camel-access-T1",
        "camel-client-T2",
        "camel-refresh-T3",
        "sec-P5",
        "camel-access-single",
        "camel-client-single",
        "camel-refresh-single",
        "sec-single-P5",
        "camel-apikey-123",
        "pascal-apikey-456",
        "camel-authtok-789",
        "camel-sesstok-111",
        "camel-privkey-222",
        "camel-userpwd-333",
        "camel-dbcred-444",
        "camel-bearer-555",
        "camel-csrf-666",
        "camel-passphrase-777",
        "pascal-oauth-888",
        "drv-apikey-hash-1",
        "drv-apikey-val-2",
        "drv-apikey-enc-3",
        "drv-apikey-b64-4",
        "drv-apikey-raw-5",
        "drv-apikey-snake-6",
        "drv-apikey-upper-7",
        "drv-priv-val-8",
        "drv-priv-hash-9",
        "drv-sign-val-10",
        "drv-enc-val-11",
        "drv-acc-val-12",
        "esc-json-access-1",
        "esc-json-secret-2",
        "esc-json-refresh-3",
        "MARK_DQ_ESC_4",
        "MARK_SQ_ESC_5",
        "ver-access-v2",
        "ver-refresh-v2",
        "ver-id-v1",
        "ver-clientsec-v2",
        "ver-apikey-v2",
        "ver-secval-v2",
        "ver-pwdhash-v2",
        "ver-getpwd-v2",
        "root-auth-val",
        "root-sess-val",
        "root-pass-hash",
        "unsep-sec-val",
        "unsep-pwd-hash",
        "op-or-assign-sec",
        "op-plus-assign-sec",
        "MARK_VT_SECRET_8",
        "MARK_FF_SECRET_9",
        "b64RealBasicCred99",
        "sess_real_secret",
        "r5-chain-1",
        "r5-chain-2",
        "r5-chain-3",
        "r5-chain-4",
        "r5-chain-5",
        "r5-chain-6",
        "r5-chain-7",
        "r5-chain-8",
        "r5-chain-9",
        "r5-chain-10",
        "r5-chain-11",
        "r5-chain-12",
        "r5-chain-13",
        "r5-chain-14",
        "r5-chain-15",
        "r5-chain-16",
        "r5-chain-17",
        "opaque-r5-w1",
        "opaque-r5-w2",
        "opaque-r5-w3",
        "opaque-r5-w4",
        "opaque-r5-w5",
        "opaque-r5-w6",
        "opaque-r5-w7",
        "opaque-r5-w8",
        "opaque-r5-w9",
        "opaque-r5-w10",
        "CustomR5StrongStatus",
        "r5-ver-1",
        "r5-ver-2",
        "r5-ver-3",
        "r5-ver-4",
        "r5-ver-5",
        "r5-ver-dot",
        "MARK_BT_ESC_R5",
        "r5-voc-1",
        "r5-voc-2",
        "r5-voc-3",
        "r5-voc-4",
        "r5-voc-5",
        "r5-voc-6",
        "r5-voc-7",
        "r5-voc-8",
        "r5-voc-9",
        "r5-voc-10",
        "r5-voc-11",
        "r5-voc-12",
        "r5-voc-13",
        "r5-voc-14",
        "r5-voc-15",
        "r5-voc-16",
        "r5-voc-17",
        "r5-voc-18",
        "r5-voc-19",
        "r5-voc-20",
        "r5-voc-21",
        "r5-voc-22",
        "r5-voc-23",
        "r5-voc-24",
        "r5-op-minus",
        "r5-op-mul",
        "r5-op-shl",
        "r5-op-mod",
        "opaque-r6-m1",
        "opaque-r6-m2",
        "opaque-r6-m3",
        "opaque-r6-m4",
        "opaque-r6-m5",
        "opaque-r6-tok-list",
        "opaque-r6-mt1",
        "opaque-r6-mt2",
        "opaque-r6-ms1",
        "opaque-r6-ms2",
        "opaque-r6-ts1",
        "opaque-r6-ra1",
        "r6-prot-payload",
        "r6-dec-1",
        "r6-dec-2",
        "r6-dec-3",
        "r6-dec-4",
        "r6-dec-5",
        "r6-dec-6",
        "r6-unm-1",
        "r6-unm-2",
        "r6-ser-1",
        "r6-salt-1",
        "r6-deser-1",
        "r6-unsalt-1",
        "r6-unseal-1",
        "r6-unwrap-1",
        "r6-unprot-1",
        "r6-clear-1",
        "r6-bodies-1",
        "r6-exp-1",
        "r6-dump-1",
        "r6-plu-1",
        "r6-plu-2",
        "r6-plu-3",
        "r6-plu-4",
        "r6-code-1",
        "r6-code-2",
        "r6-code-3",
        "r6-code-4",
        "r6-code-5",
        "r6-code-6",
        "r6-code-7",
        "r6-code-8",
        "r6-code-9",
        "r6-code-10",
        "r6-code-11",
        "r6-code-12",
        "r6-code-13",
        "r6-code-14",
        "r6-ver-rel2",
        "r6-ver-bld7",
        "r6-ver-v2beta",
        "r6-ver-v2fin",
        "r6-ver-v2p1",
        "r6-ver-g1",
        "r6-ver-g2",
        "r6-ver-g3",
        "r6-ver-g4",
        "r6-ver-g5",
        "r6-ver-g6",
        "r6-ver-g7",
        "opaque-clip-r6-m1",
        "opaque-clip-r6-m2",
        "opaque-clip-r6-m3",
        "clip-r6-dec",
        "clip-r6-unm",
        "clip-r6-salt",
        "clip-r6-plu",
        "clip-r6-bcode",
        "clip-r6-ucode",
        "clip-r6-rel2",
        "clip-r6-v2beta",
        "clip-r6-v2p1",
        "clip-camel-apikey-123",
        "clip-camel-privkey-222",
        "clip-camel-userpwd-333",
        "clip-camel-dbcred-444",
        "clip-camel-bearer-555",
        "clip-camel-csrf-666",
        "clip-passphrase-777",
        "clip-drv-apikey-hash",
        "clip-drv-priv-val",
        "clip-esc-json-tok",
        "CLIP_DQ_ESC",
        "clip-ver-tok-v2",
        "clip-unsep-pwdhash",
        "clip-or-assign",
        "clip-plus-assign",
        "CLIP_VT_SECRET",
        "CLIP_FF_SECRET",
        "clipRealBasicCred88",
        "clip_sess_real_secret",
        "clip-r5-chain-1",
        "clip-r5-chain-2",
        "opaque-clip-r5",
        "opaque-clip-r5-auth",
        "clip-r5-ver2",
        "clip-r5-v20",
        "clip-r5-v2h",
        "CLIP_BT_ESC_R5",
        "clip-r5-enc",
        "clip-r5-acode",
        "clip-r5-pcode",
        "clip-r5-minus",
        "clip-r5-shl",
        "opaque-r7-mint1",
        "opaque-r7-mc1",
        "opaque-r7-pt1",
        "opaque-r7-pt2",
        "opaque-r7-tc1",
        "opaque-r7-bt1",
        "opaque-r7-mtv1",
        "opaque-r7-mcv1",
        "opaque-r7-mtvh1",
        "opaque-r7-cks1",
        "opaque-r7-pc1",
        "opaque-r7-pcs1",
        "opaque-r7-cp1",
        "opaque-r7-cpv1",
        "r7-hmac-secret",
        "r7-ser-secret",
        "r7-enc-secret",
        "opaque-ct-r7-1",
        "tok-live-r7-1",
        "sec-unm-r7-1",
        "sha256-r7-real",
        "dig-r7-real",
        "CustomR7StrictCore1",
        "CustomR7StrictCore2",
        "CustomR7StrictCore3",
        "CustomR7StrictCore4",
        "123456",
        "654321",
        "1__000",
        "1_.5",
        "_1000",
        "0x123456789",
        "123456789012345678901",
        "real-plain-secret-r8",
        "real-pt-secret-r8",
        "real-clr-secret-r8",
        "opaque-r8-bodies",
        "real-val-secret-r8",
        "real-sval-secret-r8",
        "CustomR8NonBoolVal1",
        "CustomR8NonBoolVal2",
        "CustomR8StrongStatus1",
        "CustomR8StrongStatus2",
        "CustomR8StrongStatus3",
        "CustomR8StrongStatus4",
        "0x0123456789abcdef",
        "0b10101010101010101",
        "CustomR8BadNum3",
        "CustomR8BadNum4",
        "0o777777777777",
        "0x10%",
        "CustomR8BadNum7",
        "1,,000",
        ",100",
        "1,0000",
        "1_000,000",
        "50%%",
        "CustomR8BadNum13",
        "CustomR8BadNum14",
        "1.2.3",
        "r8-raw-secret-99",
        "a1b2c3d4e5f60718",
        "c2VjcmV0X2I2NF9yOA==",
        "CustomR8StrongStatus5",
        "CustomR8StrongStatus6",
        "CustomR10BadHexEd1",
        "CustomR10BadHexEd2",
        "CustomR10BadMixedCase",
        "CustomR10BadMixedCase2",
        "CustomR10BadMixedCase3",
        "CustomR10BadGibberish",
        "CustomR10BadNoVowel",
        "CustomR10BadTooLong",
        "CustomR10BadSecretStem",
        "CustomR10BadPassStem",
        "CustomR10BadTokenStem",
        "CustomR10BadSecStem2",
        "CustomR10BadApiKeyStem",
        "CustomR10BadCookieStem",
        "CustomR10BadCipherStem",
        "CustomR10BadNonIng1",
        "CustomR10BadNonIng2",
        "CustomR10BadDigitIng",
        "CustomR10BadSepIng",
        "CustomR10BadSepIng2",
        "CustomR10BadSepIng3",
        "CustomR10StrongSaving",
        "CustomR10StrongPub",
        "CustomR10StrongFetch",
        "CustomR10CarrierSaving",
        "CustomR10CarrierUpload",
        "deadbeed",
        "feedfeed",
        "aBcDeFing",
        "AbCdEfGhIng",
        "MySecretIng",
        "xkcdqwrtying",
        "xqzpting",
        "verylongopaqueprocessing",
        "mysecreted",
        "passwording",
        "tokening",
        "secreting",
        "apikeying",
        "cookieing",
        "ciphering",
        "mysecretpass",
        "huntertwo",
        "saving123",
        "saving-MARK1",
        "s:opaque-saving",
        "tok_fetching_99",
        "enc:r7-plural-ct-1",
        "opaque-r7-plural-hmac",
        "opaque-r7-plural-sig",
        "opaque-r7-plural-sigs",
        "enc:r7-plural-cipher-1",
        "clip-r8-plain-secret",
        "opaque-clip-r8-bodies",
        "opaque-clip-r7-mt",
        "opaque-clip-r7-mint",
        "opaque-clip-r7-mc",
        "opaque-clip-r7-pt",
        "opaque-clip-r7-pts",
        "opaque-clip-r7-tc",
        "opaque-clip-r7-bt",
        "opaque-clip-r7-mtv",
        "opaque-clip-r7-mcv",
        "should-be-stripped-by-key-name",
        "hyphen-auth-tok-888",
        "dot-hyphen-secret",
        "dXNlcjpwYXNz",
        "secret_token_xyz",
        "deadbeef",
        "topsecret",
        "sk-1234567890abcdef",
        "sk-proj-abc",
        "eyJhbGciOiJIUzI1",
    };
    for (const auto &secret : forbidden) {
      CHECK(exp.json.find(secret) == std::string::npos,
            ("12. secret stripped from export: " + secret).c_str());
    }
    CHECK(exp.json.find("Hello DotIsle!") != std::string::npos,
          "12. safe setting preserved");
    CHECK(exp.json.find("Policy: allow") != std::string::npos &&
              exp.json.find("shortcutKey") != std::string::npos &&
              exp.json.find("tokenCount: 4096") != std::string::npos &&
              exp.json.find("maxTokenValue: 4096") != std::string::npos &&
              exp.json.find("maxTokenValueHash") != std::string::npos &&
              exp.json.find("tokenCountValue: 128") != std::string::npos &&
              exp.json.find("totalTokenValue: 8192") != std::string::npos &&
              exp.json.find("cookiePolicyValue") != std::string::npos &&
              exp.json.find("basicAuth=enabled") != std::string::npos &&
              exp.json.find("userSession=active") != std::string::npos &&
              exp.json.find("userSession=required") != std::string::npos &&
              exp.json.find("proxyAuth: optional") != std::string::npos &&
              exp.json.find("loginSession=prompt") != std::string::npos &&
              exp.json.find("basicAuth=default") != std::string::npos &&
              exp.json.find("userAuth=inherit") != std::string::npos &&
              exp.json.find("serverAuth=always") != std::string::npos &&
              exp.json.find("adminSession=never") != std::string::npos &&
              exp.json.find("enableAuth=true") != std::string::npos &&
              exp.json.find("activeSession=none") != std::string::npos &&
              exp.json.find("maxSession=100") != std::string::npos &&
              exp.json.find("guestSession=guest") != std::string::npos &&
              exp.json.find("anonAuth=anonymous") != std::string::npos &&
              exp.json.find("emptySession=empty") != std::string::npos &&
              exp.json.find("laxAuth=lax") != std::string::npos &&
              exp.json.find("readySession=ready") != std::string::npos &&
              exp.json.find("openSession=open") != std::string::npos &&
              exp.json.find("sessionTimeout: 3600") != std::string::npos &&
              exp.json.find("maxSessions: 10") != std::string::npos &&
              exp.json.find("authRetries: 3") != std::string::npos &&
              exp.json.find("passwordProtected=true") != std::string::npos &&
              exp.json.find("passwordProtected=false") != std::string::npos &&
              exp.json.find("passwordEncrypted=true") != std::string::npos &&
              exp.json.find("apiKeyEncrypted=false") != std::string::npos &&
              exp.json.find("secretProtected=yes") != std::string::npos &&
              exp.json.find("secretEncrypted=false") != std::string::npos &&
              exp.json.find("sessionProtected=true") != std::string::npos &&
              exp.json.find("sessionEncrypted=false") != std::string::npos &&
              exp.json.find("tokenEncrypted=true") != std::string::npos &&
              exp.json.find("passwordHashed=true") != std::string::npos &&
              exp.json.find("tokenSigned=false") != std::string::npos &&
              exp.json.find("secretMasked=true") != std::string::npos &&
              exp.json.find("apiKeyEncoded=false") != std::string::npos &&
              exp.json.find("maxActiveSession=100") != std::string::npos &&
              exp.json.find("totalActiveSession=200") != std::string::npos &&
              exp.json.find("totalUserSession=300") != std::string::npos &&
              exp.json.find("maxConcurrentSessions=50") != std::string::npos &&
              exp.json.find("maxSession=3.5") != std::string::npos &&
              exp.json.find("timeoutSession=30") != std::string::npos &&
              exp.json.find("retryAuth=3") != std::string::npos &&
              exp.json.find("sessions=10") != std::string::npos &&
              exp.json.find("tokens=100") != std::string::npos &&
              exp.json.find("userSession=valid") != std::string::npos &&
              exp.json.find("basicAuth=automatic") != std::string::npos &&
              exp.json.find("proxyAuth=custom") != std::string::npos &&
              exp.json.find("userAuth=basic") != std::string::npos &&
              exp.json.find("serverAuth=remote") != std::string::npos &&
              exp.json.find("loginSession=static") != std::string::npos &&
              exp.json.find("adminSession=dynamic") != std::string::npos &&
              exp.json.find("guestSession=readonly") != std::string::npos &&
              exp.json.find("totalSession=infinite") != std::string::npos &&
              exp.json.find("apiKeyEncoded=true") != std::string::npos &&
              exp.json.find("tokenEncoded=true") != std::string::npos &&
              exp.json.find("apiKeyDecoded=true") != std::string::npos &&
              exp.json.find("tokenDecrypted=false") != std::string::npos &&
              exp.json.find("secretValueUnmasked=false") != std::string::npos &&
              exp.json.find("passwordUnmasked=true") != std::string::npos &&
              exp.json.find("apiKeySerialized=true") != std::string::npos &&
              exp.json.find("apiKeyCiphertext=false") != std::string::npos &&
              exp.json.find("passwordHmac=true") != std::string::npos &&
              exp.json.find("passwordHash=true") != std::string::npos &&
              exp.json.find("apiKeyDigest=false") != std::string::npos &&
              exp.json.find("tokenSignatures=true") != std::string::npos &&
              exp.json.find("tokenSignatures=false") != std::string::npos &&
              exp.json.find("tokenSigs=true") != std::string::npos &&
              exp.json.find("apiKeyCiphers=false") != std::string::npos &&
              exp.json.find("passwordHmacs=true") != std::string::npos &&
              exp.json.find("maxTokenValueHash: 4096") != std::string::npos &&
              exp.json.find("maxCookieValue=512") != std::string::npos &&
              exp.json.find("maxSession=1700000000000") != std::string::npos &&
              exp.json.find("userSession=revoked") != std::string::npos &&
              exp.json.find("basicAuth=allowed") != std::string::npos &&
              exp.json.find("loginSession=completed") != std::string::npos &&
              exp.json.find("proxyAuth=trusted") != std::string::npos &&
              exp.json.find("adminSession=locked") != std::string::npos &&
              exp.json.find("userAuth=forbidden") != std::string::npos &&
              exp.json.find("serverAuth=rejected") != std::string::npos &&
              exp.json.find("userSession=unapproved") != std::string::npos &&
              exp.json.find("basicAuth=prohibited") != std::string::npos &&
              exp.json.find("proxyAuth=exempt") != std::string::npos &&
              exp.json.find("loginSession=bypassed") != std::string::npos &&
              exp.json.find("adminSession=current") != std::string::npos &&
              exp.json.find("userAuth=cleared") != std::string::npos &&
              exp.json.find("serverAuth=reset") != std::string::npos &&
              exp.json.find("activeSession=busy") != std::string::npos &&
              exp.json.find("apiKeyCleartext=false") != std::string::npos &&
              exp.json.find("passwordPlaintext=false") != std::string::npos &&
              exp.json.find("apiKeyClear=false") != std::string::npos &&
              exp.json.find("secretBodies=false") != std::string::npos &&
              exp.json.find("apiKeyValue=false") != std::string::npos &&
              exp.json.find("secretValue=true") != std::string::npos &&
              exp.json.find("apiKeyCiphertexts=false") != std::string::npos &&
              exp.json.find("passwordCiphers=true") != std::string::npos &&
              exp.json.find("apiKeySignatures=false") != std::string::npos &&
              exp.json.find("tokenSigs=false") != std::string::npos &&
              exp.json.find("apiKeyRaw=false") != std::string::npos &&
              exp.json.find("passwordRaw=false") != std::string::npos &&
              exp.json.find("passwordPlain=false") != std::string::npos &&
              exp.json.find("apiKeyHex=false") != std::string::npos &&
              exp.json.find("tokenHex=true") != std::string::npos &&
              exp.json.find("passwordBase64=false") != std::string::npos &&
              exp.json.find("apiKeyB64=false") != std::string::npos &&
              exp.json.find("apiKeyText=false") != std::string::npos &&
              exp.json.find("passwordString=false") != std::string::npos &&
              exp.json.find("apiKeyBytes=false") != std::string::npos &&
              exp.json.find("0xdead_beef") != std::string::npos &&
              exp.json.find("0b1111_0000") != std::string::npos &&
              exp.json.find("0o755") != std::string::npos &&
              exp.json.find("1,000,000") != std::string::npos &&
              exp.json.find("-1,000.25") != std::string::npos &&
              exp.json.find("99.5%") != std::string::npos &&
              exp.json.find("1,000%") != std::string::npos &&
              exp.json.find("userSession=starting") != std::string::npos &&
              exp.json.find("userSession=stopping") != std::string::npos &&
              exp.json.find("userSession=pausing") != std::string::npos &&
              exp.json.find("userSession=resuming") != std::string::npos &&
              exp.json.find("userSession=restarting") != std::string::npos &&
              exp.json.find("userSession=retrying") != std::string::npos &&
              exp.json.find("userSession=updating") != std::string::npos &&
              exp.json.find("loginSession=authenticating") != std::string::npos &&
              exp.json.find("loginSession=authorizing") != std::string::npos &&
              exp.json.find("loginSession=verifying") != std::string::npos &&
              exp.json.find("adminSession=upgrading") != std::string::npos &&
              exp.json.find("proxyAuth=negotiate") != std::string::npos &&
              exp.json.find("userAuth=ntlm") != std::string::npos &&
              exp.json.find("basicAuth=digest") != std::string::npos &&
              exp.json.find("serverAuth=kerberos") != std::string::npos &&
              exp.json.find("basicAuth=mutual-tls") != std::string::npos &&
              exp.json.find("userSession=in_progress") != std::string::npos &&
              exp.json.find("loginSession=pausing") != std::string::npos &&
              exp.json.find("loginSession=authorizing") != std::string::npos &&
              exp.json.find("userSession=saving") != std::string::npos &&
              exp.json.find("loginSession=fetching") != std::string::npos &&
              exp.json.find("adminSession=preparing") != std::string::npos &&
              exp.json.find("loginSession=installing") != std::string::npos &&
              exp.json.find("adminSession=restoring") != std::string::npos &&
              exp.json.find("loginSession=registering") != std::string::npos &&
              exp.json.find("userSession=uploading") != std::string::npos &&
              exp.json.find("adminSession=downloading") != std::string::npos &&
              exp.json.find("loginSession=publishing") != std::string::npos &&
              exp.json.find("userSession=Saving") != std::string::npos &&
              exp.json.find("loginSession=PUBLISHING") != std::string::npos &&
              exp.json.find("userSession=indexing") != std::string::npos &&
              exp.json.find("adminSession=archiving") != std::string::npos &&
              exp.json.find("loginSession=deploying") != std::string::npos &&
              exp.json.find("userSession=deploying") != std::string::npos &&
              exp.json.find("loginSession=bypassing") != std::string::npos &&
              exp.json.find("loginSession=Saved") != std::string::npos &&
              exp.json.find("adminSession=PUBLISHED") != std::string::npos &&
              exp.json.find("cred-ref-001") != std::string::npos &&
              exp.json.find("tokenizer") != std::string::npos &&
              exp.json.find("releaseNotes") != std::string::npos,
          "12. non-sensitive settings preserved without false positives");
    CHECK(exp.json.find("Normal copied text") != std::string::npos &&
              exp.json.find("\"s2\"") != std::string::npos &&
              exp.json.find("\"s3\"") != std::string::npos &&
              exp.json.find("\"s4\"") != std::string::npos &&
              exp.json.find("\"s5\"") != std::string::npos &&
              exp.json.find("\"s6\"") != std::string::npos &&
              exp.json.find("\"s7\"") != std::string::npos &&
              exp.json.find("\"s8\"") != std::string::npos &&
              exp.json.find("\"s9\"") != std::string::npos,
          "12. safe clipboard entries preserved without false positives");
    CHECK(exp.json.find("\"l1\"") == std::string::npos &&
              exp.json.find("\"l6\"") == std::string::npos &&
              exp.json.find("\"l7\"") == std::string::npos &&
              exp.json.find("\"l8\"") == std::string::npos &&
              exp.json.find("\"l9\"") == std::string::npos &&
              exp.json.find("\"l10\"") == std::string::npos &&
              exp.json.find("\"l11\"") == std::string::npos &&
              exp.json.find("\"l12\"") == std::string::npos &&
              exp.json.find("\"l13\"") == std::string::npos &&
              exp.json.find("\"l14\"") == std::string::npos &&
              exp.json.find("\"l15\"") == std::string::npos &&
              exp.json.find("\"l16\"") == std::string::npos &&
              exp.json.find("\"l17\"") == std::string::npos &&
              exp.json.find("\"l18\"") == std::string::npos &&
              exp.json.find("\"l19\"") == std::string::npos &&
              exp.json.find("\"l20\"") == std::string::npos &&
              exp.json.find("\"l21\"") == std::string::npos &&
              exp.json.find("\"l22\"") == std::string::npos &&
              exp.json.find("\"l23\"") == std::string::npos &&
              exp.json.find("\"l24\"") == std::string::npos &&
              exp.json.find("\"l25\"") == std::string::npos &&
              exp.json.find("\"l26\"") == std::string::npos &&
              exp.json.find("\"l27\"") == std::string::npos &&
              exp.json.find("\"l28\"") == std::string::npos &&
              exp.json.find("\"l29\"") == std::string::npos &&
              exp.json.find("\"l45\"") == std::string::npos &&
              exp.json.find("\"l46\"") == std::string::npos &&
              exp.json.find("\"l47\"") == std::string::npos,
          "12. sensitive clipboard entries dropped completely");
    fs::remove_all(dir);
  }

  // 13. 真实模型白名单（AiQuotaSources.site/agent、CalendarSources.kind/username）与 mail-account.dpapi
  {
    fs::path dir = makeTempDir("real_model_allowlist");
    writeAll(
        dir / "settings.json",
        R"({
          "SettingsTheme": "Dark",
          "AiQuotaSources": [
            {"id":"q1","provider":"claude","site":"https://claude.ai","agent":"claude-code","enabled":true,"cookie":"secret-cookie","apiKey":"sk-secret"}
          ],
          "CalendarSources": [
            {"id":"c1","kind":"caldav","name":"Work","url":"https://cal.example.com/dav","username":"alice@example.com","enabled":true,"password":"cal-secret"}
          ]
        })");
    writeAll(dir / "mail-account.dpapi", "DPAPI_BLOB_SECRET_BYTES");
    ExportOptions opts;
    ExportResult exp = exportConfigBackupWithOptions(dir, {}, nullptr, opts);
    CHECK(exp.success, "13. real model export succeeded");
    CHECK(exp.json.find("https://claude.ai") != std::string::npos &&
              exp.json.find("claude-code") != std::string::npos,
          "13. AiQuotaSources site and agent preserved");
    CHECK(exp.json.find("caldav") != std::string::npos &&
              exp.json.find("alice@example.com") != std::string::npos,
          "13. CalendarSources kind and username preserved");
    CHECK(exp.json.find("secret-cookie") == std::string::npos &&
              exp.json.find("sk-secret") == std::string::npos &&
              exp.json.find("cal-secret") == std::string::npos &&
              exp.json.find("DPAPI_BLOB_SECRET_BYTES") == std::string::npos,
          "13. credentials and DPAPI bytes stripped");
    bool hasMailHint = false;
    for (const auto &h : exp.reenterCredentials) {
      if (h.id == "mail_auth_code")
        hasMailHint = true;
    }
    CHECK(hasMailHint,
          "13. mail-account.dpapi presence triggered mail_auth_code hint");
    fs::remove_all(dir);
  }

  // 14. 事务日志严格 Schema 校验与 Fail-Closed 崩溃恢复
  {
    // 14a. 截断损坏的 journal 必须 fail-closed：不删除 backupDir，返回 recovered=false 且有 error
    fs::path dir = makeTempDir("corrupt_journal");
    writeAll(dir / "settings.json", R"({"SettingsTheme":"Light"})");
    writeAll(dir / ".dotisle-migration-backup" / "bak-0.bak",
             R"({"SettingsTheme":"OriginalSafe"})");
    writeAll(dir / ".dotisle-migration-journal.json", "{truncated json");

    RecoveryResult rec = recoverPendingBackupTransaction(dir);
    CHECK(!rec.recovered && !rec.error.ok(),
          "14a. truncated journal fails closed with error");
    CHECK(fs::exists(dir / ".dotisle-migration-journal.json"),
          "14a. truncated journal preserved for manual inspection");
    CHECK(fs::exists(dir / ".dotisle-migration-backup" / "bak-0.bak"),
          "14a. backupDir preserved on corrupt journal");
    // 在存在损坏 journal 时，导入必须中止而非覆盖
    ImportResult imp = importConfigBackupBytes(dir, R"({"version":1})");
    CHECK(!imp.success,
          "14a. import aborts when pending journal recovery fails");
    fs::remove_all(dir);

    // 14b. 未知 version / 未知 state / 越权路径 innocent.txt 必须拒绝，不得删除 innocent.txt
    fs::path dir2 = makeTempDir("malicious_journal");
    writeAll(dir2 / "innocent.txt", "DO NOT DELETE");
    writeAll(
        dir2 / ".dotisle-migration-journal.json",
        R"({"version":999,"state":"committing","files":[{"relativePath":"innocent.txt","existedBefore":false,"backupName":"","stagingName":"stage-0.bin"}]})");
    RecoveryResult rec2 = recoverPendingBackupTransaction(dir2);
    CHECK(!rec2.recovered && !rec2.error.ok(),
          "14b. unsupported journal version rejected");
    CHECK(fs::exists(dir2 / "innocent.txt"),
          "14b. innocent.txt untouched on bad version");

    writeAll(
        dir2 / ".dotisle-migration-journal.json",
        R"({"version":1,"state":"something-new","files":[{"relativePath":"settings.json","existedBefore":false,"backupName":"","stagingName":"stage-0.bin"}]})");
    RecoveryResult rec3 = recoverPendingBackupTransaction(dir2);
    CHECK(!rec3.recovered && !rec3.error.ok(),
          "14b. unknown journal state rejected");

    writeAll(
        dir2 / ".dotisle-migration-journal.json",
        R"({"version":1,"state":"committing","files":[{"relativePath":"innocent.txt","existedBefore":false,"backupName":"","stagingName":"stage-0.bin"}]})");
    RecoveryResult rec4 = recoverPendingBackupTransaction(dir2);
    CHECK(!rec4.recovered && !rec4.error.ok(),
          "14b. unauthorized relativePath innocent.txt rejected");
    CHECK(fs::exists(dir2 / "innocent.txt"),
          "14b. innocent.txt NOT deleted by malicious journal");

    // 14c. 恶意 journal 伪造 existedBefore=false 指向真实 settings.json（缺失 stage / 假 stage 哈希不符 / 编号错配）
    const std::string realSettings = R"({"SettingsTheme":"RealUserConfig"})";
    writeAll(dir2 / "settings.json", realSettings);
    // Case 1: 缺失 stage-0.bin
    writeAll(
        dir2 / ".dotisle-migration-journal.json",
        std::string(R"({"version":1,"state":"committing","files":[{"relativePath":"settings.json","existedBefore":false,"backupName":"","backupSha256":"","stagingName":"stage-0.bin","stagingSha256":")") +
            sha256Hex("fake-stage") + R"("}]})");
    RecoveryResult rec5 = recoverPendingBackupTransaction(dir2);
    CHECK(!rec5.recovered && !rec5.error.ok(),
          "14c. malicious journal missing stage-0.bin rejected");
    CHECK(readAll(dir2 / "settings.json") == realSettings,
          "14c. real settings.json NOT deleted when stage-0.bin missing");

    // Case 2: stage-0.bin 存在且与 stagingSha256 匹配，但与真实 settings.json 内容不符
    const std::string fakeStage = R"({"SettingsTheme":"AttackerStage"})";
    writeAll(dir2 / ".dotisle-migration-staging" / "stage-0.bin", fakeStage);
    writeAll(
        dir2 / ".dotisle-migration-journal.json",
        std::string(R"({"version":1,"state":"committing","files":[{"relativePath":"settings.json","existedBefore":false,"backupName":"","backupSha256":"","stagingName":"stage-0.bin","stagingSha256":")") +
            sha256Hex(fakeStage) + R"("}]})");
    RecoveryResult rec6 = recoverPendingBackupTransaction(dir2);
    CHECK(!rec6.recovered && !rec6.error.ok(),
          "14c. forged existedBefore=false with mismatched target hash rejected");
    CHECK(readAll(dir2 / "settings.json") == realSettings,
          "14c. real settings.json preserved when target hash != staging hash");

    // Case 3: stage-0.bin 哈希被篡改
    writeAll(
        dir2 / ".dotisle-migration-journal.json",
        std::string(R"({"version":1,"state":"committing","files":[{"relativePath":"settings.json","existedBefore":false,"backupName":"","backupSha256":"","stagingName":"stage-0.bin","stagingSha256":")") +
            sha256Hex("wrong-hash") + R"("}]})");
    RecoveryResult rec7 = recoverPendingBackupTransaction(dir2);
    CHECK(!rec7.recovered && !rec7.error.ok(),
          "14c. stage hash mismatch rejected");
    CHECK(readAll(dir2 / "settings.json") == realSettings,
          "14c. real settings.json preserved on stage hash mismatch");

    // Case 4: 条目编号与文件名错配（index 0 指向 stage-1.bin）
    writeAll(dir2 / ".dotisle-migration-staging" / "stage-1.bin", realSettings);
    writeAll(
        dir2 / ".dotisle-migration-journal.json",
        std::string(R"({"version":1,"state":"committing","files":[{"relativePath":"settings.json","existedBefore":false,"backupName":"","backupSha256":"","stagingName":"stage-1.bin","stagingSha256":")") +
            sha256Hex(realSettings) + R"("}]})");
    RecoveryResult rec8 = recoverPendingBackupTransaction(dir2);
    CHECK(!rec8.recovered && !rec8.error.ok(),
          "14c. index/filename mismatch (stage-1.bin at index 0) rejected");
    CHECK(readAll(dir2 / "settings.json") == realSettings,
          "14c. real settings.json preserved on index mismatch");

    // Case 5: existedBefore=true 但 bak-0.bak 哈希不符（必须 fail-closed 保留现场与真实配置）
    const std::string tamperedBak = R"({"SettingsTheme":"TamperedBackup"})";
    writeAll(dir2 / ".dotisle-migration-backup" / "bak-0.bak", tamperedBak);
    writeAll(
        dir2 / ".dotisle-migration-journal.json",
        std::string(R"({"version":1,"state":"committing","files":[{"relativePath":"settings.json","existedBefore":true,"backupName":"bak-0.bak","backupSha256":")") +
            sha256Hex("expected-other-bak") +
            R"(","stagingName":"stage-0.bin","stagingSha256":")" +
            sha256Hex(fakeStage) + R"("}]})");
    RecoveryResult rec9 = recoverPendingBackupTransaction(dir2);
    CHECK(!rec9.recovered && rec9.error.code == "BACKUP_HASH_MISMATCH",
          "14c. bak-0.bak hash mismatch rejected");
    CHECK(readAll(dir2 / "settings.json") == realSettings,
          "14c. real settings.json preserved on bak hash mismatch");
    CHECK(fs::exists(dir2 / ".dotisle-migration-journal.json") &&
              fs::exists(dir2 / ".dotisle-migration-backup" / "bak-0.bak"),
          "14c. journal and backup artifacts preserved on bak hash mismatch");

    // Case 6: existedBefore=true 但 bak 编号错配（index 0 指向 bak-1.bak）
    writeAll(dir2 / ".dotisle-migration-backup" / "bak-1.bak", tamperedBak);
    writeAll(
        dir2 / ".dotisle-migration-journal.json",
        std::string(R"({"version":1,"state":"committing","files":[{"relativePath":"settings.json","existedBefore":true,"backupName":"bak-1.bak","backupSha256":")") +
            sha256Hex(tamperedBak) +
            R"(","stagingName":"stage-0.bin","stagingSha256":")" +
            sha256Hex(fakeStage) + R"("}]})");
    RecoveryResult rec10 = recoverPendingBackupTransaction(dir2);
    CHECK(!rec10.recovered && !rec10.error.ok(),
          "14c. bak index/filename mismatch (bak-1.bak at index 0) rejected");
    CHECK(readAll(dir2 / "settings.json") == realSettings,
          "14c. real settings.json preserved on bak index mismatch");

    fs::remove_all(dir2);
  }

  // 15. 符号链接与硬链接路径逃逸防护（目录符号链接 + 硬链接）
  {
#ifndef _WIN32
    fs::path outsideDir = makeTempDir("symlink_outside");
    fs::path srcDir = makeTempDir("symlink_src");
    fs::path dstDir = makeTempDir("symlink_dst");
    writeAll(srcDir / "settings.json", R"({"SettingsTheme":"Dark"})");
    writeAll(srcDir / "clipboard_images" / "ok.png",
             std::string_view("\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR", 16));
    ExportOptions expOpts;
    expOpts.includeClipboard = true;
    expOpts.includeClipboardImages = true;
    ExportResult exp =
        exportConfigBackupWithOptions(srcDir, {}, nullptr, expOpts);
    CHECK(exp.success, "15. prepared valid clipboard backup");

    // 预置 dataDir/clipboard_images 为指向 outsideDir 的符号链接
    std::error_code ec;
    fs::create_directory_symlink(outsideDir, dstDir / "clipboard_images", ec);
    if (!ec) {
      ImportResult imp = importConfigBackupBytes(dstDir, exp.json);
      CHECK(!imp.success,
            "15. import rejected symlinked clipboard_images directory");
      CHECK(!fs::exists(outsideDir / "ok.png"),
            "15. no file written outside dataDir via symlinked clipboard_images");
    }

    // 硬链接导出防护：指向外部文件的硬链接不应被导出
    fs::path hlDir = makeTempDir("hardlink_src");
    writeAll(hlDir / "settings.json", R"({"SettingsTheme":"Dark"})");
    fs::create_directories(hlDir / "clipboard_images");
    writeAll(outsideDir / "secret.png",
             std::string_view("\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDRSECRET", 22));
    fs::create_hard_link(outsideDir / "secret.png",
                         hlDir / "clipboard_images" / "linked.png", ec);
    if (!ec) {
      ExportResult hlExp =
          exportConfigBackupWithOptions(hlDir, {}, nullptr, expOpts);
      CHECK(hlExp.success, "15. export with hardlinked image succeeded safely");
      CHECK(hlExp.json.find("linked.png") == std::string::npos,
            "15. hardlinked clipboard image skipped during export");
    }
    fs::remove_all(outsideDir);
    fs::remove_all(srcDir);
    fs::remove_all(dstDir);
    fs::remove_all(hlDir);
#endif
  }

  // 16. 导入端越界归一化
  {
    fs::path dir = makeTempDir("type_norm");
    writeAll(dir / "settings.json",
             R"({"SettingsTheme":"Dark","CompactWidth":99999,"Language":"xx"})");
    ExportOptions expOpts;
    ExportResult exp = exportConfigBackupWithOptions(dir, {}, nullptr, expOpts);
    CHECK(exp.success, "16. export out-of-range settings succeeded");

    fs::path dstDir = makeTempDir("type_norm_dst");
    ImportResult imp = importConfigBackupBytes(dstDir, exp.json);
    CHECK(imp.success,
          "16. import out-of-range settings succeeded with normalization");
    std::string written = readAll(dstDir / "settings.json");
    CHECK(written.find("\"CompactWidth\": 420") != std::string::npos ||
              written.find("\"CompactWidth\":420") != std::string::npos,
          "16. CompactWidth clamped to 420");
    CHECK(written.find("\"zh-CN\"") != std::string::npos,
          "16. unknown Language normalized to zh-CN");
    fs::remove_all(dir);
    fs::remove_all(dstDir);
  }

  // 17. 空文件、>16 MiB、不可读文件场景下的备份读取与回滚安全（绝不吞错删除原文件）
  {
    fs::path srcDir = makeTempDir("rb_edge_src");
    writeAll(srcDir / "settings.json",
             R"({"SettingsTheme":"Dark","CompactWidth":300})");
    writeAll(srcDir / "preferences.json", R"({"schema":3,"dark":true})");
    ExportOptions expOpts;
    ExportResult exp = exportConfigBackupWithOptions(srcDir, {}, nullptr, expOpts);
    CHECK(exp.success, "17. prepared valid 2-file backup");

    // 17a. 原 settings.json 为 0 字节空文件：导入第 2 个文件注入失败，回滚后原 0 字节文件必须完整保留
    fs::path emptyDir = makeTempDir("rb_empty");
    writeAll(emptyDir / "settings.json", "");
    writeAll(emptyDir / "preferences.json", R"({"schema":3,"dark":false})");
    ImportResult emptyImp =
        importConfigBackupBytes(emptyDir, exp.json, /*failAfterFileIndex=*/1);
    CHECK(!emptyImp.success && emptyImp.transactionRolledBack,
          "17a. empty settings.json mid-transaction failure rolled back cleanly");
    CHECK(fs::exists(emptyDir / "settings.json") &&
              fs::file_size(emptyDir / "settings.json") == 0,
          "17a. original 0-byte settings.json preserved (NOT deleted!)");
    CHECK(readAll(emptyDir / "preferences.json") ==
              R"({"schema":3,"dark":false})",
          "17a. original preferences.json preserved");
    fs::remove_all(emptyDir);

    // 17b. 原 settings.json 超过 16 MiB：Phase 1 备份读取失败必须中止导入并保留原文件
    fs::path bigDir = makeTempDir("rb_oversized");
    std::string bigPayload(kMaxBackupBytes + 64, 'A');
    writeAll(bigDir / "settings.json", bigPayload);
    ImportResult bigImp = importConfigBackupBytes(bigDir, exp.json);
    CHECK(!bigImp.success && bigImp.error.code == "FILE_TOO_LARGE",
          "17b. oversized (>16 MiB) existing settings.json aborts import");
    CHECK(fs::exists(bigDir / "settings.json") &&
              fs::file_size(bigDir / "settings.json") == bigPayload.size(),
          "17b. oversized original settings.json untouched");
    fs::remove_all(bigDir);

#ifndef _WIN32
    // 17c. 原 settings.json 不可读（chmod 000）：Phase 1 必须中止导入且绝不按不存在处理
    if (::geteuid() != 0) {
      fs::path unreadableDir = makeTempDir("rb_unreadable");
      writeAll(unreadableDir / "settings.json", R"({"SettingsTheme":"Keep"})");
      std::error_code pEc;
      fs::permissions(unreadableDir / "settings.json", fs::perms::none,
                      fs::perm_options::replace, pEc);
      if (!pEc) {
        ImportResult uImp =
            importConfigBackupBytes(unreadableDir, exp.json, /*failAfterFileIndex=*/1);
        CHECK(!uImp.success && !uImp.transactionRolledBack,
              "17c. unreadable existing settings.json aborts Phase 1");
        fs::permissions(unreadableDir / "settings.json",
                        fs::perms::owner_read | fs::perms::owner_write,
                        fs::perm_options::replace, pEc);
        CHECK(readAll(unreadableDir / "settings.json") ==
                  R"({"SettingsTheme":"Keep"})",
              "17c. unreadable original settings.json preserved intact");
      }
      fs::remove_all(unreadableDir);
    }
#endif
    fs::remove_all(srcDir);
  }

  // 18. 1 MiB 对抗输入无 ReDoS 线性扫描性能断言
  {
    fs::path perfDir = makeTempDir("dlp_1mib_perf");
    std::string chunk =
        "maxActiveSession=1_000_000; apiKeyEncoded=false; userSession=completed; "
        "accessTokenV2Beta1=ok; releaseNotes=v2.0-beta.1; ";
    std::string bigSafe;
    bigSafe.reserve(1024 * 1024 + chunk.size());
    while (bigSafe.size() < 1024 * 1024) {
      bigSafe += chunk;
    }
    writeAll(perfDir / "settings.json",
             std::string("{\"SettingsTheme\":\"Dark\",\"SafeBlob\":\"") +
                 bigSafe + "\"}");
    const auto t0 = std::chrono::steady_clock::now();
    ExportResult perfExp = exportConfigBackup(perfDir);
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0)
            .count();
    CHECK(perfExp.success, "18. 1 MiB adversarial DLP export succeeds");
    CHECK(elapsedMs < 5000,
          "18. 1 MiB adversarial DLP export completes linearly (<5000 ms)");
    fs::remove_all(perfDir);
  }

  // 19. Pure C++23 UTF-8 BOM stripping & write-guard policy (State A/B/C)
  {
    using namespace island::settings_merge;
    CHECK(island::settings_merge::stripUtf8Bom("\xEF\xBB\xBF{\"dataDirectory\":\"D:\\\\DotIsle\"}") ==
              "{\"dataDirectory\":\"D:\\\\DotIsle\"}",
          "19. stripUtf8Bom removes 3-byte UTF-8 BOM");
    CHECK(island::settings_merge::stripUtf8Bom("{\"plain\":true}") == "{\"plain\":true}",
          "19. stripUtf8Bom leaves non-BOM input unchanged");
    CHECK(island::settings_merge::stripUtf8Bom("\xEF\xBB") == "\xEF\xBB",
          "19. stripUtf8Bom handles short input safely");
    CHECK(canPersistSettings(false, true),
          "19. canPersistSettings allows healthy config with directory");
    CHECK(!canPersistSettings(true, true),
          "19. canPersistSettings blocks State C invalidSettings");
    CHECK(!canPersistSettings(false, false),
          "19. canPersistSettings blocks empty directory");
    CHECK(!canPersistSettings(true, false),
          "19. canPersistSettings blocks invalidSettings + empty directory");
  }

  // 20. State B bounded recursive deep-merge of partial nested objects + depth cap
  {
    using namespace island::settings_merge;
    const std::string legacyJson = R"({
      "sideDock": {"edge": "Right"},
      "taskbar": {"positionPct": 42, "noLyricDisplay": {"customText": "CustomIdle"}},
      "idleFallback": {"pauseGraceSeconds": 30},
      "ReminderPlugins": {"hydration": {"enabled": true, "servingMl": 350}},
      "AiQuotaMonitor": {"enabled": true, "claude": true},
      "AiSessionMonitor": {"enabled": true, "activeWindowSec": 900},
      "Motion": {"Radius": 24, "Spring": {"Stiffness": 420}},
      "MusicCustomLayout": {"enabled": true, "gap": 12},
      "CalendarSync": {"enabled": true},
      "MultiMonitor": {"enabled": true},
      "PluginCards": {"maxCards": 12},
      "ImAggregator": {"wechat": true}
    })";
    JsonValue parsed;
    CHECK(parseJsonStrict(legacyJson, parsed), "20. parse legacy nested JSON");
    JsonValue norm = normalizeSettingsJsonValue(parsed, false);
    const auto &o = norm.asObject();

    // sideDock keeps edge=Right and fills yRatio=0.45, englishRotate90=true
    const auto &sd = o.at("sideDock").asObject();
    CHECK(sd.at("edge").asString() == "Right", "20. sideDock.edge preserved");
    CHECK(sd.at("yRatio").asNumber() == 0.45, "20. sideDock.yRatio default filled");
    CHECK(sd.at("englishRotate90").asBool() == true, "20. sideDock.englishRotate90 default filled");

    // taskbar + nested taskbar.noLyricDisplay
    const auto &tb = o.at("taskbar").asObject();
    CHECK(tb.at("positionPct").asNumber() == 42.0, "20. taskbar.positionPct preserved");
    CHECK(tb.at("autoAvoidIcons").asBool() == true, "20. taskbar.autoAvoidIcons default filled");
    const auto &nld = tb.at("noLyricDisplay").asObject();
    CHECK(nld.at("customText").asString() == "CustomIdle", "20. taskbar.noLyricDisplay.customText preserved");
    CHECK(nld.at("searching").asString() == "Title", "20. taskbar.noLyricDisplay.searching default filled");

    // idleFallback
    const auto &idle = o.at("idleFallback").asObject();
    CHECK(idle.at("pauseGraceSeconds").asNumber() == 30.0, "20. idleFallback.pauseGraceSeconds preserved");
    CHECK(idle.at("mode").asString() == "FallbackChain", "20. idleFallback.mode default filled");

    // ReminderPlugins.hydration + ReminderPlugins.sedentary
    const auto &rp = o.at("ReminderPlugins").asObject();
    CHECK(rp.at("hydration").asObject().at("enabled").asBool() == true, "20. ReminderPlugins.hydration.enabled preserved");
    CHECK(rp.at("hydration").asObject().at("servingMl").asNumber() == 350.0, "20. ReminderPlugins.hydration.servingMl preserved");
    CHECK(rp.at("hydration").asObject().at("goalMl").asNumber() == 2000.0, "20. ReminderPlugins.hydration.goalMl default filled");
    CHECK(rp.at("sedentary").asObject().at("minutes").asNumber() == 45.0, "20. ReminderPlugins.sedentary.minutes default filled");

    // AiQuotaMonitor & AiSessionMonitor (including previously missing fields)
    CHECK(o.at("AiQuotaMonitor").asObject().at("claude").asBool() == true, "20. AiQuotaMonitor.claude preserved");
    CHECK(o.at("AiQuotaMonitor").asObject().at("relayCurrency").asString() == "USD", "20. AiQuotaMonitor.relayCurrency default filled");
    const auto &asmObj = o.at("AiSessionMonitor").asObject();
    CHECK(asmObj.at("enabled").asBool() == true, "20. AiSessionMonitor.enabled preserved");
    CHECK(asmObj.at("activeWindowSec").asNumber() == 900.0, "20. AiSessionMonitor.activeWindowSec preserved");
    CHECK(asmObj.at("staleThresholdSec").asNumber() == 600.0, "20. AiSessionMonitor.staleThresholdSec default filled");
    CHECK(asmObj.at("staleRetentionSec").asNumber() == 1800.0, "20. AiSessionMonitor.staleRetentionSec default filled");
    CHECK(asmObj.at("approvalTimeoutSec").asNumber() == 300.0, "20. AiSessionMonitor.approvalTimeoutSec default filled");

    // Motion & Motion.Spring
    const auto &mo = o.at("Motion").asObject();
    CHECK(mo.at("Radius").asNumber() == 24.0, "20. Motion.Radius preserved");
    CHECK(mo.at("Duration").asNumber() == 480.0, "20. Motion.Duration default filled");
    const auto &sp = mo.at("Spring").asObject();
    CHECK(sp.at("Stiffness").asNumber() == 420.0, "20. Motion.Spring.Stiffness preserved");
    CHECK(sp.at("Damping").asNumber() == 28.0, "20. Motion.Spring.Damping default filled");
    CHECK(sp.at("Mass").asNumber() == 0.8, "20. Motion.Spring.Mass default filled");

    // MusicCustomLayout, CalendarSync, MultiMonitor, PluginCards, ImAggregator
    const auto &mcl = o.at("MusicCustomLayout").asObject();
    CHECK(mcl.at("enabled").asBool() == true, "20. MusicCustomLayout.enabled preserved");
    CHECK(mcl.at("gap").asNumber() == 12.0, "20. MusicCustomLayout.gap preserved");
    CHECK(mcl.at("coverSize").asNumber() == 56.0, "20. MusicCustomLayout.coverSize default filled");
    CHECK(o.at("CalendarSync").asObject().at("enabled").asBool() == true, "20. CalendarSync.enabled preserved");
    CHECK(o.at("CalendarSync").asObject().at("refreshMinutes").asNumber() == 15.0, "20. CalendarSync.refreshMinutes default filled");
    CHECK(o.at("MultiMonitor").asObject().at("routingMode").asString() == "Mirror", "20. MultiMonitor.routingMode default filled");
    CHECK(o.at("PluginCards").asObject().at("maxCards").asNumber() == 12.0, "20. PluginCards.maxCards preserved");
    CHECK(o.at("PluginCards").asObject().at("refreshIntervalMs").asNumber() == 2000.0, "20. PluginCards.refreshIntervalMs default filled");
    CHECK(o.at("ImAggregator").asObject().at("wechat").asBool() == true, "20. ImAggregator.wechat preserved");
    CHECK(o.at("ImAggregator").asObject().at("maxConversations").asNumber() == 24.0, "20. ImAggregator.maxConversations default filled");

    // Recursion depth cap (> kMaxSettingsMergeDepth) does not crash or overflow
    JsonValue deepDst = JsonValue::Object{};
    JsonValue deepSrc = JsonValue::Object{};
    JsonValue *curD = &deepDst;
    JsonValue *curS = &deepSrc;
    for (int i = 0; i < kMaxSettingsMergeDepth + 8; ++i) {
      curD->asObject()["nest"] = JsonValue::Object{};
      curS->asObject()["nest"] = JsonValue::Object{};
      curD = &curD->asObject()["nest"];
      curS = &curS->asObject()["nest"];
    }
    curS->asObject()["leaf"] = JsonValue(true);
    deepMergeObject(deepDst, deepSrc, 0);
    CHECK(deepDst.isObject(), "20. bounded deepMergeObject survives >16 depth");
  }

  // 21. Malformed Motion.Spring & non-string media arrays recover per-element
  {
    using namespace island::settings_merge;
    const std::string hostileJson = R"({
      "SettingsTheme": "Dark",
      "Motion": {"Radius": 22, "Spring": "not-an-object", "Curve": [2.0, -1.0]},
      "SelectedSources": ["Netease", 123, null, true, {"bad":1}, "Spotify", "netease"],
      "IgnoredSources": [false, "Browser", 99, "Kugou"],
      "LocalFolders": [123, "relative/path", "C:\\Lyrics", "D:/Music", "C:\\lyrics", null]
    })";
    JsonValue parsed;
    CHECK(parseJsonStrict(hostileJson, parsed), "21. parse hostile valid JSON");
    JsonValue norm = normalizeSettingsJsonValue(parsed, false);
    const auto &o = norm.asObject();

    CHECK(o.at("SettingsTheme").asString() == "Dark", "21. valid sibling field preserved");
    const auto &mo = o.at("Motion").asObject();
    CHECK(mo.at("Radius").asNumber() == 22.0, "21. Motion.Radius preserved");
    CHECK(mo.at("Spring").isObject(), "21. non-object Motion.Spring recovered to object");
    CHECK(mo.at("Spring").asObject().at("Stiffness").asNumber() == 380.0, "21. Motion.Spring.Stiffness default restored");
    CHECK(mo.at("Curve").isNull(), "21. invalid Motion.Curve reset to null");

    const auto &sel = o.at("SelectedSources").asArray();
    CHECK(sel.size() == 2 && sel[0].asString() == "Netease" && sel[1].asString() == "Spotify",
          "21. SelectedSources drops non-strings and deduplicates case-insensitively");
    const auto &ign = o.at("IgnoredSources").asArray();
    CHECK(ign.size() == 2 && ign[0].asString() == "Browser" && ign[1].asString() == "Kugou",
          "21. IgnoredSources drops non-strings");
    const auto &fld = o.at("LocalFolders").asArray();
    CHECK(fld.size() == 2 && fld[0].asString() == "C:\\Lyrics" && fld[1].asString() == "D:/Music",
          "21. LocalFolders drops non-strings and invalid relative paths");

    // Legacy AllowedSources with mixed non-string elements
    JsonValue legacyAllowed;
    CHECK(parseJsonStrict(R"({"AllowedSources":["Netease", 42, null, "Spotify"]})", legacyAllowed),
          "21. parse legacy AllowedSources");
    JsonValue normAllowed = normalizeSettingsJsonValue(legacyAllowed, false);
    CHECK(!normAllowed.asObject().contains("AllowedSources"), "21. AllowedSources removed after migration");
    CHECK(normAllowed.asObject().at("PlayerFilterVersion").asNumber() == 2.0, "21. PlayerFilterVersion set to 2");
    CHECK(normAllowed.asObject().at("IgnoredSources").asArray().size() == 7,
          "21. AllowedSources migration ignored non-strings and computed 7 excluded players");

    // Non-empty user arrays whose entries are all invalid fall back to canonical defaults
    JsonValue allInvalid;
    CHECK(parseJsonStrict(R"({"SelectedSources":[123,null,{"x":1}],"LocalFolders":["relative/nope",42]})",
                          allInvalid),
          "21. parse all-invalid non-empty media arrays");
    JsonValue normAllInvalid = normalizeSettingsJsonValue(allInvalid, false);
    CHECK(normAllInvalid.asObject().at("SelectedSources").asArray().size() ==
              canonicalDefaultSettingsObject().asObject().at("SelectedSources").asArray().size() &&
              !normAllInvalid.asObject().at("SelectedSources").asArray().empty(),
          "21. all-invalid SelectedSources falls back to non-empty canonical defaults");
  }

  // 22. Named Pipe framing, >64 KiB oversized error, chunked full-write loop, and historyOpen resolver
  {
    using namespace island::pipe_framing;

    // Fragmented request assembly with CRLF
    PipeRequestFrameReader reader(kMaxPipeRequestBytes);
    CHECK(reader.append("{\"version\":1,") == FrameStatus::Incomplete,
          "22. fragmented chunk 1 incomplete");
    CHECK(reader.append("\"command\":\"ping\"}\r\n") == FrameStatus::Complete,
          "22. fragmented chunk 2 completes frame");
    CHECK(reader.line() == "{\"version\":1,\"command\":\"ping\"}",
          "22. CRLF stripped cleanly");

    // Exact 65536-byte payload accepted
    PipeRequestFrameReader exactReader(kMaxPipeRequestBytes);
    std::string exactPayload(kMaxPipeRequestBytes, 'a');
    CHECK(exactReader.append(exactPayload.substr(0, 32768)) == FrameStatus::Incomplete,
          "22. exact first half incomplete");
    CHECK(exactReader.append(exactPayload.substr(32768) + "\n") == FrameStatus::Complete,
          "22. exact 65536 bytes + newline accepted");
    CHECK(exactReader.line().size() == kMaxPipeRequestBytes,
          "22. exact payload length preserved");

    // 65537-byte payload rejected with TooLarge and structured JSON error
    PipeRequestFrameReader overReader(kMaxPipeRequestBytes);
    std::string overPayload(kMaxPipeRequestBytes + 1, 'b');
    CHECK(overReader.append(overPayload.substr(0, 40000)) == FrameStatus::Incomplete,
          "22. oversized first chunk incomplete");
    CHECK(overReader.append(overPayload.substr(40000) + "\n") == FrameStatus::TooLarge,
          "22. 65537-byte payload rejected as TooLarge");
    CHECK(overReader.sawNewlineWhileOversized(),
          "22. newline seen while oversized recorded");

    const std::string errLine = oversizedRequestErrorJson();
    CHECK(!errLine.empty() && errLine.back() == '\n',
          "22. oversized error response is newline-delimited");
    JsonValue errJson;
    CHECK(parseJsonStrict(errLine.substr(0, errLine.size() - 1), errJson) &&
              errJson.isObject(),
          "22. oversized error response is valid JSON object");
    CHECK(errJson.asObject().at("success").asBool() == false,
          "22. oversized error success == false");
    CHECK(errJson.asObject().at("errorCode").asString() == "REQUEST_TOO_LARGE",
          "22. oversized errorCode == REQUEST_TOO_LARGE");

    // Chunked full-write loop for >64 KiB response with partial writes
    std::string largeResp(150000, 'X');
    largeResp.back() = '\n';
    std::string received;
    int writeCalls = 0;
    const bool wroteAll = writeAllChunks(
        largeResp,
        [&](const char *ptr, std::size_t len, std::size_t &outWritten) {
          ++writeCalls;
          // Simulate partial WriteFile completing only 5000 bytes at a time
          const std::size_t partial = std::min<std::size_t>(len, 5000);
          received.append(ptr, partial);
          outWritten = partial;
          return true;
        },
        32768);
    CHECK(wroteAll && received == largeResp && writeCalls == 30,
          "22. writeAllChunks completes 150KB response across partial writes without truncation");

    // Zero-byte stall must fail immediately instead of looping infinitely
    const bool stallRes = writeAllChunks(
        "hello\n",
        [](const char *, std::size_t, std::size_t &outWritten) {
          outWritten = 0;
          return true;
        });
    CHECK(!stallRes, "22. writeAllChunks fails on zero-byte stall");

    // historyOpen resolver: structured sourceId, appId, ASCII whitespace trimming, whitespace-only rejection, legacy string lookup
    auto lookup = [](std::string_view id) -> std::string {
      if (id == "evt-1") return "App.WeChat";
      if (id == "evt-ws") return "   \t\r\n  ";
      return {};
    };
    CHECK(resolveHistoryOpenSource({"evt-1", "App.Direct", ""}, "", lookup) == "App.Direct",
          "22. historyOpen prefers explicit sourceId");
    CHECK(resolveHistoryOpenSource({"evt-1", "  App.Direct \t\r\n", "App.Fallback"}, "", lookup) == "App.Direct",
          "22. historyOpen trims ASCII whitespace on sourceId and prefers it over appId");
    CHECK(resolveHistoryOpenSource({"evt-1", "   ", "  App.ViaAppId \n"}, "", lookup) == "App.ViaAppId",
          "22. historyOpen falls back to trimmed appId when sourceId is whitespace-only");
    CHECK(resolveHistoryOpenSource({"evt-1", "", ""}, "", lookup) == "App.WeChat",
          "22. historyOpen resolves sourceId by structured id");
    CHECK(resolveHistoryOpenSource({"  evt-1\t", " ", "\r\n"}, "", lookup) == "App.WeChat",
          "22. historyOpen trims ASCII whitespace on structured id");
    CHECK(resolveHistoryOpenSource({"", "", ""}, "  evt-1 \n", lookup) == "App.WeChat",
          "22. historyOpen backward-compatible bare string id trims ASCII whitespace");
    CHECK(resolveHistoryOpenSource({"   ", "\t", "\r\n"}, "  \t\n ", lookup).empty(),
          "22. historyOpen rejects whitespace-only payload");
    CHECK(resolveHistoryOpenSource({"evt-ws", "", ""}, "", lookup).empty(),
          "22. historyOpen rejects whitespace-only lookup result");
    CHECK(resolveHistoryOpenSource({"missing", "", ""}, "", lookup).empty(),
          "22. historyOpen returns empty for missing source");
  }

  // 23. Motion.Gap, IslandTopGap, and Motion/Spring clamping parity
  {
    using namespace island::settings_merge;
    JsonValue defs = canonicalDefaultSettingsObject();
    const auto &defObj = defs.asObject();
    CHECK(defObj.at("AutoStart").asBool() == false, "23. AutoStart default false");
    CHECK(defObj.at("TimerMonoDigits").asBool() == true, "23. TimerMonoDigits default true");
    CHECK(defObj.at("ExpandedComponentColor").asString() == "#A9E6CD",
          "23. ExpandedComponentColor default #A9E6CD");
    CHECK(defObj.at("CapsuleCornerRadius").asNumber() == 21.0,
          "23. CapsuleCornerRadius default 21");
    CHECK(defObj.at("IslandTopGap").asNumber() == 3.0, "23. IslandTopGap default 3");
    const auto &defMotion = defObj.at("Motion").asObject();
    CHECK(defMotion.at("Gap").asNumber() == 8.0, "23. Motion.Gap default 8");
    const auto &defSpring = defMotion.at("Spring").asObject();
    CHECK(defSpring.at("Stiffness").asNumber() == 380.0, "23. Spring.Stiffness default 380");
    CHECK(defSpring.at("Damping").asNumber() == 28.0, "23. Spring.Damping default 28");
    CHECK(defSpring.at("Mass").asNumber() == 0.8, "23. Spring.Mass default 0.8");

    JsonValue outOfBounds;
    CHECK(parseJsonStrict(
              R"({"IslandTopGap":99,"Motion":{"Radius":2,"Duration":5000,"CollapseDuration":10,"Gap":50,"Spring":{"Stiffness":50,"Damping":200,"Mass":0.05}}})",
              outOfBounds),
          "23. parse out-of-bounds motion JSON");
    JsonValue clamped = normalizeSettingsJsonValue(outOfBounds, false);
    const auto &co = clamped.asObject();
    CHECK(co.at("IslandTopGap").asNumber() == 32.0, "23. IslandTopGap clamped to 32");
    const auto &cm = co.at("Motion").asObject();
    CHECK(cm.at("Radius").asNumber() == 8.0, "23. Motion.Radius clamped to 8");
    CHECK(cm.at("Duration").asNumber() == 1200.0, "23. Motion.Duration clamped to 1200");
    CHECK(cm.at("CollapseDuration").asNumber() == 150.0, "23. Motion.CollapseDuration clamped to 150");
    CHECK(cm.at("Gap").asNumber() == 24.0, "23. Motion.Gap clamped to 24");
    const auto &cs = cm.at("Spring").asObject();
    CHECK(cs.at("Stiffness").asNumber() == 100.0, "23. Spring.Stiffness clamped to 100");
    CHECK(cs.at("Damping").asNumber() == 80.0, "23. Spring.Damping clamped to 80");
    CHECK(cs.at("Mass").asNumber() == 0.3, "23. Spring.Mass clamped to 0.3");
  }

  // 24. clipboard_history_core imagePath sanitization, resolveExportOptions, and backup re-export image retention
  {
    using namespace island::clipboard_core;

    // Valid relative paths
    CHECK(sanitizeClipboardImagePath("clipboard_images/clip1.png") == "clipboard_images/clip1.png",
          "24. valid clipboard_images/clip1.png accepted");
    CHECK(sanitizeClipboardImagePath("clipboard_images\\clip_2.webp") == "clipboard_images/clip_2.webp",
          "24. backslash normalized to forward slash");
    CHECK(sanitizeClipboardImagePathWide(L"clipboard_images\\shot-1.png") == L"clipboard_images/shot-1.png",
          "24. wide path normalized");

    // Unsafe paths must all be rejected
    const std::vector<std::string> unsafePaths = {
        "",
        "clip1.png",
        "other_dir/clip1.png",
        "clipboard_images/",
        "clipboard_images/.",
        "clipboard_images/..",
        "clipboard_images/../settings.json",
        "../clipboard_images/clip1.png",
        "clipboard_images/sub/clip1.png",
        "clipboard_images/a..b.png",
        "/clipboard_images/clip1.png",
        "\\clipboard_images\\clip1.png",
        "\\\\server\\share\\clip1.png",
        "C:/clipboard_images/clip1.png",
        "C:\\clipboard_images\\clip1.png",
        "C:clip1.png",
        "clipboard_images/clip1.png:ads",
        "clipboard_images/clip\x01.png",
        "clipboard_images/clip\n.png",
        " clipboard_images/clip1.png",
        "clipboard_images/clip1.png ",
        "clipboard_images/clip1.png.",
        "clipboard_images/CON.png",
        "clipboard_images/nul.jpg",
        "clipboard_images/COM1.png",
    };
    for (const auto &bad : unsafePaths) {
      CHECK(sanitizeClipboardImagePath(bad).empty(),
            ("24. unsafe imagePath rejected: " + bad).c_str());
    }
    CHECK(sanitizeClipboardImagePathWide(L"clipboard_images/../evil.png").empty(),
          "24. wide traversal rejected");
    CHECK(sanitizeClipboardImagePathWide(L"C:\\clipboard_images\\a.png").empty(),
          "24. wide drive letter rejected");
    CHECK(sanitizeClipboardImagePathWide(L"clipboard_images/a\x07.png").empty(),
          "24. wide control char rejected");

    // backup::resolveExportOptions truth table
    {
      const auto d0 = resolveExportOptions();
      CHECK(!d0.includeClipboard && !d0.includeClipboardImages,
            "24. resolveExportOptions defaults to false/false");
      const auto d1 = resolveExportOptions(true, std::nullopt);
      CHECK(d1.includeClipboard && d1.includeClipboardImages,
            "24. includeClipboard=true defaults includeClipboardImages=true");
      const auto d2 = resolveExportOptions(true, false);
      CHECK(d2.includeClipboard && !d2.includeClipboardImages,
            "24. includeClipboard=true with includeClipboardImages=false");
      const auto d3 = resolveExportOptions(false, true);
      CHECK(!d3.includeClipboard && !d3.includeClipboardImages,
            "24. includeClipboard=false forces includeClipboardImages=false");
    }

    // Backup import -> reload & rewrite clipboard_history.json via clipboard_history_core -> second export preserves image
    const fs::path srcDir = makeTempDir("reexport_src");
    const fs::path dstDir = makeTempDir("reexport_dst");
    writeAll(srcDir / "settings.json", R"({"SettingsTheme":"Dark","ClipboardHistoryEnabled":true})");
    writeAll(srcDir / "clipboard_history.json", R"([
      {"id":"cb-img-1","text":"image-caption","pinned":false,"copiedAt":1700000100,"imagePath":"clipboard_images/clip1.png"}
    ])");
    const std::string pngBytes("\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDRsample", 22);
    writeAll(srcDir / "clipboard_images" / "clip1.png", pngBytes);

    const auto opts = resolveExportOptions(true, true);
    const auto exp1 = exportConfigBackupWithOptions(srcDir, {}, nullptr, opts);
    CHECK(exp1.success && exp1.clipboardEntryCount == 1u && exp1.clipboardImageCount == 1u,
          "24. first export includes clipboard entry and image");

    const auto imp = importConfigBackupBytes(dstDir, exp1.json);
    CHECK(imp.success && imp.clipboardRestoredCount == 1u && imp.clipboardImageRestoredCount == 1u,
          "24. import restores clipboard entry and image");

    // Simulate ClipboardHistory::load() + new capture + save() preserving sanitized imagePath
    JsonValue reloadedClip;
    CHECK(parseJsonStrict(readAll(dstDir / "clipboard_history.json"), reloadedClip) && reloadedClip.isArray(),
          "24. restored clipboard_history.json parses cleanly");
    JsonValue::Array rewritten;
    for (const auto &entry : reloadedClip.asArray()) {
      JsonValue::Object outObj = entry.asObject();
      if (auto it = outObj.find("imagePath"); it != outObj.end() && it->second.isString()) {
        const std::string safeImg = sanitizeClipboardImagePath(it->second.asString());
        if (!safeImg.empty()) {
          outObj["imagePath"] = JsonValue(safeImg);
        } else {
          outObj.erase(it);
        }
      }
      rewritten.push_back(JsonValue(std::move(outObj)));
    }
    JsonValue::Object extraEntry;
    extraEntry["id"] = JsonValue("cb-new-2");
    extraEntry["text"] = JsonValue("post-import-text");
    extraEntry["pinned"] = JsonValue(false);
    extraEntry["copiedAt"] = JsonValue(1700000200);
    rewritten.push_back(JsonValue(std::move(extraEntry)));
    writeAll(dstDir / "clipboard_history.json", serializePrettyJson(JsonValue(std::move(rewritten))));

    const auto exp2 = exportConfigBackupWithOptions(dstDir, {}, nullptr, opts);
    CHECK(exp2.success && exp2.clipboardEntryCount == 2u && exp2.clipboardImageCount == 1u,
          "24. second export after clipboard rewrite preserves clipboardImageCount == 1");
    CHECK(exp2.json.find("clipboard_images/clip1.png") != std::string::npos,
          "24. second export preserves imagePath reference");

    std::error_code ec;
    fs::remove_all(srcDir, ec);
    fs::remove_all(dstDir, ec);
  }

  // ---- Suite 25: Strict UTF-8 validation in parseJsonStrict & IslandModuleOrder null/array/scalar ----
  {
    JsonValue parsed;
    std::string err;

    const std::string badUtf8 = std::string("{\"Display\":\"") + "\xFF\xFE" + "\"}";
    CHECK(!parseJsonStrict(badUtf8, parsed, &err),
          "25. parseJsonStrict rejects 0xFF 0xFE bytes in string");

    const std::string gbkJson = std::string("{\"Display\":\"") + "\xD6\xF7\xC6\xC1" + "\"}";
    CHECK(!parseJsonStrict(gbkJson, parsed, &err),
          "25. parseJsonStrict rejects GBK Chinese bytes in string");

    const std::string truncatedUtf8 = std::string("{\"Display\":\"") + "\xE4\xB8" + "\"}";
    CHECK(!parseJsonStrict(truncatedUtf8, parsed, &err),
          "25. parseJsonStrict rejects truncated UTF-8 sequence");

    const std::string surrogateUtf8 = std::string("{\"Display\":\"") + "\xED\xA0\x80" + "\"}";
    CHECK(!parseJsonStrict(surrogateUtf8, parsed, &err),
          "25. parseJsonStrict rejects UTF-16 surrogate bytes");

    const std::string validBomUtf8 = std::string("\xEF\xBB\xBF") + "{\"Display\":\"\xE4\xB8\xBB\xE5\xB1\x8F\"}";
    CHECK(parseJsonStrict(validBomUtf8, parsed, &err) && parsed.isObject(),
          "25. parseJsonStrict accepts valid UTF-8 with BOM");

    CHECK(parseJsonStrict("null", parsed, &err) && parsed.isNull() && !parsed.isObject(),
          "25. bare null parses as non-object");
    CHECK(parseJsonStrict("[]", parsed, &err) && parsed.isArray() && !parsed.isObject(),
          "25. array root parses as non-object");

    CHECK(island::settings_merge::detail::isValidModuleOrder(JsonValue(nullptr)),
          "25. IslandModuleOrder accepts canonical null");
    JsonValue::Array validOrd{JsonValue("music"), JsonValue("devices"),
                              JsonValue("verification"), JsonValue("focus"),
                              JsonValue("quota")};
    CHECK(island::settings_merge::detail::isValidModuleOrder(JsonValue(validOrd)),
          "25. IslandModuleOrder accepts valid 5-module array");
    JsonValue::Array dupOrd{JsonValue("music"), JsonValue("music"),
                            JsonValue("verification"), JsonValue("focus"),
                            JsonValue("quota")};
    CHECK(!island::settings_merge::detail::isValidModuleOrder(JsonValue(dupOrd)),
          "25. IslandModuleOrder rejects duplicate module array");
    CHECK(!island::settings_merge::detail::isValidModuleOrder(JsonValue("music")),
          "25. IslandModuleOrder rejects scalar string");
  }

  // 26. 滑块样式前置类型校验、21 项音效键契约与废弃 Mini 枚举收敛回归
  {
    // 26a. ProgressBarThumbSelection 负向用例：null / 整数 / 布尔 / 非法名称 / 缺失或损坏 MusicCustomLayout
    JsonValue cfg = island::settings_merge::canonicalDefaultSettingsObject();
    std::string thumbErr;
    CHECK(!island::settings_merge::applyProgressBarThumbSelection(cfg, JsonValue(nullptr), thumbErr),
          "26a. ProgressBarThumbSelection rejects null");
    CHECK(!island::settings_merge::applyProgressBarThumbSelection(cfg, JsonValue(42.0), thumbErr),
          "26a. ProgressBarThumbSelection rejects integer");
    CHECK(!island::settings_merge::applyProgressBarThumbSelection(cfg, JsonValue(true), thumbErr),
          "26a. ProgressBarThumbSelection rejects bool");
    CHECK(!island::settings_merge::applyProgressBarThumbSelection(cfg, JsonValue("InvalidThumb"), thumbErr),
          "26a. ProgressBarThumbSelection rejects unknown thumb style");

    // 缺失或损坏的 MusicCustomLayout 必须按需安全补建而不崩不抛异常
    cfg.asObject().erase("MusicCustomLayout");
    CHECK(island::settings_merge::applyProgressBarThumbSelection(cfg, JsonValue("Circle"), thumbErr),
          "26a. ProgressBarThumbSelection rebuilds missing MusicCustomLayout");
    CHECK(cfg.asObject().at("MusicCustomLayout").isObject() &&
              cfg.asObject().at("MusicCustomLayout").asObject().at("thumbStyle").asString() == "Circle" &&
              cfg.asObject().at("MusicCustomLayout").asObject().at("thumbEnabled").asBool() == true &&
              cfg.asObject().at("ProgressBarThumbEnabled").asBool() == true,
          "26a. ProgressBarThumbSelection updates rebuilt MusicCustomLayout and top-level keys");

    cfg.asObject()["MusicCustomLayout"] = JsonValue("corrupted");
    CHECK(island::settings_merge::applyProgressBarThumbSelection(cfg, JsonValue("None"), thumbErr),
          "26a. ProgressBarThumbSelection repairs corrupted MusicCustomLayout on None");
    CHECK(cfg.asObject().at("MusicCustomLayout").isObject() &&
              cfg.asObject().at("MusicCustomLayout").asObject().at("thumbEnabled").asBool() == false &&
              cfg.asObject().at("ProgressBarThumbEnabled").asBool() == false,
          "26a. ProgressBarThumbSelection disables thumb cleanly on None");

    // 26b. 21 项音效键与 [0, 100] 音量边界规范校验
    const JsonValue defaultsObj = island::settings_merge::canonicalDefaultSettingsObject();
    const auto &defMap = defaultsObj.asObject();
    CHECK(defMap.contains("SoundLibraryVersion") && defMap.at("SoundLibraryVersion").asNumber() == 2.0,
          "26b. canonical defaults contain SoundLibraryVersion=2");
    const std::array<std::tuple<const char *, const char *, double>, 4> soundSpecs = {{
        {"Notification", "Soft", 35.0},
        {"Todo", "Bell", 45.0},
        {"Device", "Connect", 55.0},
        {"Timer", "Finish", 55.0},
    }};
    for (const auto &[prefix, kind, vol] : soundSpecs) {
      const std::string p(prefix);
      CHECK(defMap.contains(p + "SoundEnabled") && defMap.at(p + "SoundEnabled").asBool() == true,
            "26b. sound enabled key present");
      CHECK(defMap.contains(p + "Sound") && defMap.at(p + "Sound").asString() == kind,
            "26b. sound default kind matches sound.cpp");
      CHECK(defMap.contains(p + "SoundPath") && defMap.at(p + "SoundPath").asString().empty(),
            "26b. sound path default empty");
      CHECK(defMap.contains(p + "SoundSource") && defMap.at(p + "SoundSource").asString() == "Builtin",
            "26b. sound source default Builtin");
      CHECK(defMap.contains(p + "Volume") && defMap.at(p + "Volume").asNumber() == vol,
            "26b. sound volume default matches sound.cpp");
    }

    JsonValue legacySound;
    CHECK(parseJsonStrict(
              R"({"NotificationVolume":250,"TodoVolume":-10,"DeviceVolume":80,"TimerVolume":120,"TimerSoundPath":"C:\\Sounds\\alarm.wav","TimerSoundSource":"Invalid","HiddenDisplay":"Mini","IslandSizeMode":"Mini"})",
              legacySound, nullptr),
          "26b. parse legacy sound + Mini enum sample");
    const JsonValue norm = island::settings_merge::normalizeSettingsJsonValue(legacySound, false);
    const auto &nm = norm.asObject();
    CHECK(nm.at("NotificationVolume").asNumber() == 100.0 &&
              nm.at("TodoVolume").asNumber() == 0.0 &&
              nm.at("DeviceVolume").asNumber() == 80.0 &&
              nm.at("TimerVolume").asNumber() == 100.0,
          "26b. all 4 sound volumes clamped to [0, 100]");
    CHECK(nm.at("TimerSoundSource").asString() == "Custom",
          "26b. invalid TimerSoundSource with non-empty path migrates to Custom");
    legacySound.asObject().erase("TimerSoundSource");
    const auto migrated = island::settings_merge::normalizeSettingsJsonValue(legacySound, false);
    CHECK(migrated.asObject().at("TimerSoundSource").asString() == "Custom",
          "26b. missing TimerSoundSource with non-empty path migrates to Custom");
    CHECK(nm.at("HiddenDisplay").asString() == "Strip",
          "26c. deprecated HiddenDisplay==Mini converges to Strip");
    CHECK(nm.at("IslandSizeMode").asString() == "Classic",
          "26c. deprecated IslandSizeMode==Mini converges to Classic");
  }

  // Suite 27: Batch 5 — WidgetStudio drafts backup/reset, declarativeSpec schema key exemption,
  // MusicCardMode & 5-material normalization, and MusicModeOverrideState timeout/rollback.
  {
    // 27a. stripSensitiveFields preserves declarativeSpec.settings[i].key and declarativeSpec.actions.*.key
    JsonValue specDoc;
    CHECK(parseJsonStrict(
              R"({"declarativeSpec":{"settings":[{"key":"goal","default":8},{"key":"sk-live-secret-token-123456","default":1}],"actions":{"addCup":{"op":"increment","key":"cups"},"reset":{"op":"reset","stateKey":"cups"}}},"apiKey":"sk-should-strip"})",
              specDoc, nullptr),
          "27a. parse declarativeSpec redaction sample");
    std::vector<std::string> stripped;
    stripSensitiveFields(specDoc, &stripped, "root");
    const auto &rootObj = specDoc.asObject();
    CHECK(!rootObj.contains("apiKey"), "27a. top-level apiKey must be stripped");
    const auto &ds = rootObj.at("declarativeSpec").asObject();
    const auto &settingsArr = ds.at("settings").asArray();
    CHECK(settingsArr.size() == 2u && settingsArr[0].asObject().contains("key") &&
              settingsArr[0].asObject().at("key").asString() == "goal",
          "27a. declarativeSpec.settings[0].key='goal' must be preserved");
    CHECK(!settingsArr[1].asObject().contains("key"),
          "27a. secret-like value inside declarativeSpec.settings[1].key must still be stripped");
    const auto &actionsObj = ds.at("actions").asObject();
    CHECK(actionsObj.at("addCup").asObject().contains("key") &&
              actionsObj.at("addCup").asObject().at("key").asString() == "cups",
          "27a. declarativeSpec.actions.addCup.key='cups' must be preserved");

    // 27b. WidgetStudio/drafts.json included in backup allowlist and cleaned on factory reset
    bool foundDrafts = false;
    for (std::string_view p : kAllowedSubsystemDataFiles) {
      if (p == "WidgetStudio/drafts.json") foundDrafts = true;
    }
    CHECK(foundDrafts, "27b. WidgetStudio/drafts.json present in kAllowedSubsystemDataFiles");

    const fs::path resetDir = makeTempDir("batch5_factory_reset");
    fs::create_directories(resetDir / "WidgetStudio");
    BackupError berr;
    CHECK(atomicWriteFile(resetDir / "settings.json", R"({"Language":"zh-CN"})", berr),
          "27b. seed settings.json");
    CHECK(atomicWriteFile(resetDir / "WidgetStudio" / "provider.json", R"({"apiKey":"sk-123"})", berr),
          "27b. seed WidgetStudio/provider.json");
    CHECK(atomicWriteFile(resetDir / "WidgetStudio" / "drafts.json", R"([{"id":"d1"}])", berr),
          "27b. seed WidgetStudio/drafts.json");
    CHECK(factoryResetConfig(resetDir, true).success,
          "27b. factoryResetConfig succeeds");
    CHECK(!fs::exists(resetDir / "WidgetStudio" / "provider.json"),
          "27b. factoryResetConfig removes WidgetStudio/provider.json");
    CHECK(!fs::exists(resetDir / "WidgetStudio" / "drafts.json"),
          "27b. factoryResetConfig removes WidgetStudio/drafts.json");
    std::error_code ec;
    fs::remove_all(resetDir, ec);

    // 27c. MusicCardMode & 5 material keys normalization
    JsonValue matIn;
    CHECK(parseJsonStrict(
              R"({"MusicCardMode":"lyrics","ClassicCapsuleMaterial":"Mica","IslandMaterial":"Obsidian","MiniMaterial":"MonetBlur","MiniExpandedMaterial":"ColorCard","PopupMaterial":"UnknownMat"})",
              matIn, nullptr),
          "27c. parse music mode & material sample");
    const JsonValue matNorm = island::settings_merge::normalizeSettingsJsonValue(matIn, false);
    const auto &mm = matNorm.asObject();
    CHECK(mm.at("MusicCardMode").asString() == "LyricsOnly", "27c. MusicCardMode alias normalized");
    CHECK(mm.at("ClassicCapsuleMaterial").asString() == "MonetFrost", "27c. Mica -> MonetFrost");
    CHECK(mm.at("IslandMaterial").asString() == "SolidDark", "27c. Obsidian -> SolidDark");
    CHECK(mm.at("MiniMaterial").asString() == "MonetGlass", "27c. MonetBlur -> MonetGlass");
    CHECK(mm.at("MiniExpandedMaterial").asString() == "ColorCard", "27c. ColorCard preserved");
    CHECK(mm.at("PopupMaterial").asString() == "LiquidGlass", "27c. invalid material -> LiquidGlass");

    // 27d. MusicModeOverrideState bounded timeout and rollback
    island::settings_merge::MusicModeOverrideState ov;
    ov.begin("Split", "LyricsOnly", 1000);
    CHECK(ov.effectiveMode("Split") == "LyricsOnly", "27d. optimistic mode active before timeout");
    CHECK(!ov.reconcile("Split", 2000), "27d. still pending before 2500ms timeout");
    CHECK(ov.effectiveMode("Split") == "LyricsOnly", "27d. still optimistic at +1000ms");
    CHECK(ov.reconcile("Split", 3500), "27d. clears on 2500ms timeout");
    CHECK(ov.effectiveMode("Split") == "Split", "27d. rolls back to authoritative Split after timeout");

    ov.begin("Split", "PlayerOnly", 5000);
    CHECK(ov.reconcile("PlayerOnly", 5100), "27d. clears immediately on authoritative match");
    CHECK(!ov.pendingMode.has_value(), "27d. pendingMode cleared after confirmation");

    ov.begin("Split", "LyricsOnly", 6000);
    CHECK(ov.reconcile("Split", 6050, true), "27d. clears immediately on forceRollback");
    CHECK(ov.effectiveMode("Split") == "Split", "27d. forceRollback restores authoritative mode");
  }

  if (g_failures == 0) {
    std::printf("[PASS] config_backup_test: all 27 test suites passed.\n");
    return 0;
  }
  std::fprintf(stderr, "[FAIL] config_backup_test: %d assertion(s) failed.\n",
               g_failures);
  return 1;
}
