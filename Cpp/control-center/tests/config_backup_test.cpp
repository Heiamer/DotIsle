#include "cc/config_backup.h"
#include "cc/controller.h"
#include "cc/i18n.h"
#include "cc/ipc_client.h"
#include "cc/runtime_bridge.h"

#include "test_check.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string readFileText(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

void writeFileText(const std::filesystem::path& path, std::string_view text) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::filesystem::path locateRepoLocalesDir() {
    namespace fs = std::filesystem;
    fs::path dir = fs::path(__FILE__).parent_path();
    for (int i = 0; i < 6 && !dir.empty(); ++i) {
        fs::path candidate = dir / "Assets" / "Locales";
        if (fs::exists(candidate / "zh-CN.json") && fs::exists(candidate / "en-US.json")) {
            return candidate;
        }
        dir = dir.parent_path();
    }
    return {};
}

bool containsCjk(std::string_view utf8) {
    for (std::size_t i = 0; i + 2 < utf8.size(); ++i) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        const unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
        const unsigned char b2 = static_cast<unsigned char>(utf8[i + 2]);
        if ((b0 & 0xF0u) == 0xE0u && (b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
            const unsigned int cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
            if ((cp >= 0x4E00u && cp <= 0x9FFFu) || (cp >= 0x3400u && cp <= 0x4DBFu)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

int main() {
    using namespace dotisle::cc;
    namespace fs = std::filesystem;

    const fs::path root = fs::temp_directory_path() / "dotisle_config_backup_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);

    // 1. Pure C++23 SHA-256 test vectors + reloadSettings IPC encoding
    {
        CC_CHECK(sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        CC_CHECK(sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

        const std::string req = encodeReloadSettingsRequest();
        CC_CHECK(!req.empty() && req.back() == '\n');
        auto parsed = parseJson(req);
        CC_CHECK(parsed.has_value() && parsed->isObject());
        CC_CHECK(parsed->find("command") != nullptr && parsed->find("command")->asString() == "reloadSettings");
    }

    // 2. Versioned export structure, SHA-256 checksum, lossless unknown keys & widget file discovery
    {
        const fs::path dataDir = root / "export_case";
        fs::create_directories(dataDir, ec);

        JsonValue settingsDoc = JsonValue::object();
        settingsDoc.set("SettingsTheme", "Dark");
        settingsDoc.set("IslandMaterial", "AcrylicClassic");
        settingsDoc.set("CompactWidth", 320);
        settingsDoc.set("QuickReminderHotkey", "Ctrl+Alt+Q");
        settingsDoc.set("UnknownCustomPluginFlag", "keep-verbatim-42");
        writeFileText(dataDir / "settings.json", stringifyJson(settingsDoc, true));

        JsonValue widgetsDoc = JsonValue::object();
        widgetsDoc.set("layoutVersion", 2);
        widgetsDoc.set("gridCols", 12);
        writeFileText(dataDir / "widgets.json", stringifyJson(widgetsDoc, true));

        const fs::path exportPath = root / "manual-export.json";
        const auto expRes = exportConfigBackup(dataDir, exportPath);
        CC_CHECK(expRes.success);
        CC_CHECK(fs::is_regular_file(exportPath));

        const auto val = validateBackupFile(exportPath);
        CC_CHECK(val.valid);
        CC_CHECK(!val.isRawSettingsJson);
        CC_CHECK(val.schemaVersion == kConfigBackupSchemaVersion);
        CC_CHECK(val.checksum.size() == 64u);
        CC_CHECK(!val.exportedAt.empty());
        CC_CHECK(val.files.find("settings.json") != nullptr);
        CC_CHECK(val.files.find("widgets.json") != nullptr);
        CC_CHECK(val.files.find("desktop_widgets.json") == nullptr);
        CC_CHECK(val.files.find("settings.json")->find("UnknownCustomPluginFlag")->asString() == "keep-verbatim-42");

        // Verify tampered checksum is rejected
        std::string tampered = readFileText(exportPath);
        const auto pos = tampered.find("keep-verbatim-42");
        CC_CHECK(pos != std::string::npos);
        tampered.replace(pos, 16, "tampered-evil-99");
        const auto badVal = validateBackupJson(tampered);
        CC_CHECK(!badVal.valid);
        CC_CHECK(!badVal.error.empty());
    }

    // 3. Invalid & malicious backup rejection
    {
        CC_CHECK(!validateBackupJson("").valid);
        CC_CHECK(!validateBackupJson("{not valid json").valid);
        CC_CHECK(!validateBackupJson("[1,2,3]").valid);
        CC_CHECK(!validateBackupJson(R"({"unrelated": "payload"})").valid);

        // Unsupported schemaVersion
        JsonValue badVer = JsonValue::object();
        badVer.set("schemaVersion", 99);
        badVer.set("app", "DotIsle");
        badVer.set("files", JsonValue::object());
        badVer.set("checksum", std::string(64, '0'));
        CC_CHECK(!validateBackupJson(stringifyJson(badVer)).valid);

        // Path traversal filename in files map
        JsonValue evilFiles = JsonValue::object();
        evilFiles.set("settings.json", JsonValue::object());
        evilFiles.set("../outside.json", JsonValue::object());
        JsonValue evilEnv = JsonValue::object();
        evilEnv.set("schemaVersion", 1);
        evilEnv.set("app", "DotIsle");
        evilEnv.set("files", evilFiles);
        evilEnv.set("checksum", sha256Hex(stringifyJson(evilFiles, false)));
        CC_CHECK(!validateBackupJson(stringifyJson(evilEnv)).valid);
    }

    // 4. Raw settings.json compatibility import + pre-import rollback backup + retention rotation
    {
        const fs::path dataDir = root / "raw_import_case";
        fs::create_directories(dataDir, ec);

        // Existing config on disk
        JsonValue currentDoc = JsonValue::object();
        currentDoc.set("SettingsTheme", "Light");
        currentDoc.set("CompactWidth", 260);
        currentDoc.set("OriginalExtra", "before-import");
        writeFileText(dataDir / "settings.json", stringifyJson(currentDoc, true));

        // External raw settings.json to migrate
        const fs::path rawSrc = root / "legacy-settings.json";
        JsonValue rawDoc = JsonValue::object();
        rawDoc.set("SettingsTheme", "Dark");
        rawDoc.set("CompactWidth", 340);
        rawDoc.set("MigratedExtra", "from-raw-file");
        writeFileText(rawSrc, stringifyJson(rawDoc, true));

        SettingsStore store{};
        CC_CHECK(store.loadFromFile(dataDir / "settings.json"));
        CC_CHECK(store.settings().compactWidth == 260);

        const auto impRes = importConfigBackup(dataDir, rawSrc, store, 3);
        CC_CHECK(impRes.success);
        CC_CHECK(fs::is_regular_file(impRes.backupPath));
        CC_CHECK(impRes.backupPath.filename().string().starts_with("pre-import-"));
        CC_CHECK(store.settings().settingsTheme == "Dark");
        CC_CHECK(store.settings().compactWidth == 340);
        CC_CHECK(store.raw().find("MigratedExtra") != nullptr);
        CC_CHECK(store.raw().find("MigratedExtra")->asString() == "from-raw-file");

        // Trigger multiple auto-backups with maxAutoBackups = 3 and verify rotation
        for (int i = 0; i < 5; ++i) {
            const auto autoRes = createAutoBackup(dataDir, "pre-import", &store, 3);
            CC_CHECK(autoRes.success);
        }
        const auto listed = listBackups(dataDir);
        std::size_t autoCount = 0;
        for (const auto& entry : listed) {
            if (entry.isAutoBackup) ++autoCount;
        }
        CC_CHECK(autoCount == 3u);
    }

    // 5. Factory reset + restoreLatestBackup round-trip
    {
        const fs::path dataDir = root / "reset_case";
        fs::create_directories(dataDir, ec);

        JsonValue customDoc = JsonValue::object();
        customDoc.set("SettingsTheme", "Dark");
        customDoc.set("IslandMaterial", "LightField");
        customDoc.set("CompactWidth", 380);
        customDoc.set("UserCustomKey", "important-user-data");
        writeFileText(dataDir / "settings.json", stringifyJson(customDoc, true));
        writeFileText(dataDir / "desktop_widgets.json", R"({"widgets":[{"id":"w1"}]})");

        SettingsStore store{};
        CC_CHECK(store.loadFromFile(dataDir / "settings.json"));
        CC_CHECK(store.settings().compactWidth == 380);

        const auto resetRes = resetConfigToDefaults(dataDir, store);
        CC_CHECK(resetRes.success);
        CC_CHECK(resetRes.backupPath.filename().string().starts_with("pre-reset-"));
        CC_CHECK(fs::is_regular_file(resetRes.backupPath));
        CC_CHECK(!fs::exists(dataDir / "desktop_widgets.json"));
        CC_CHECK(store.settings().settingsTheme == "Light");
        CC_CHECK(store.settings().islandMaterial == "SmokedCrystal");
        CC_CHECK(store.settings().compactWidth == 260);
        CC_CHECK(store.raw().find("UserCustomKey") == nullptr);

        // Restore latest backup -> recovers pre-reset snapshot & desktop_widgets.json
        const auto restoreRes = restoreLatestBackup(dataDir, store);
        CC_CHECK(restoreRes.success);
        CC_CHECK(store.settings().settingsTheme == "Dark");
        CC_CHECK(store.settings().islandMaterial == "LightField");
        CC_CHECK(store.settings().compactWidth == 380);
        CC_CHECK(store.raw().find("UserCustomKey") != nullptr);
        CC_CHECK(store.raw().find("UserCustomKey")->asString() == "important-user-data");
        CC_CHECK(fs::is_regular_file(dataDir / "desktop_widgets.json"));
    }

    // 6. Controller two-step factory reset confirmation + RuntimeBridge offline & online IPC reloadSettings
    {
        const fs::path dataDir = root / "bridge_case";
        fs::create_directories(dataDir, ec);

        JsonValue initDoc = JsonValue::object();
        initDoc.set("SettingsTheme", "Dark");
        initDoc.set("ControlCenterStartPage", "settings");
        initDoc.set("CompactWidth", 350);
        writeFileText(dataDir / "settings.json", stringifyJson(initDoc, true));

        const fs::path exportedFile = root / "bridge-exported.json";
        bool onlineMode = false;
        int reloadSettingsCalls = 0;

        PlatformOps ops{};
        ops.pickBackupSavePath = [&](const fs::path&, const std::string&) -> std::optional<fs::path> {
            return exportedFile;
        };
        ops.pickBackupOpenPath = [&](const fs::path&) -> std::optional<fs::path> { return exportedFile; };

        ControlCenterState state{};
        RuntimeBridge bridge(
            state,
            [&](std::string_view cmd, const JsonValue&) -> IpcResponse {
                if (!onlineMode) {
                    return IpcResponse{false, "offline", JsonValue::object(), true};
                }
                if (cmd == "reloadSettings") {
                    ++reloadSettingsCalls;
                    JsonValue payload = JsonValue::object();
                    payload.set("reloaded", true);
                    return IpcResponse{true, {}, std::move(payload), false};
                }
                return IpcResponse{true, {}, JsonValue::object(), false};
            },
            dataDir, ops);
        bridge.bootstrap();

        CC_CHECK(state.activePage == PageId::System);
        CC_CHECK(state.themeMode == ThemeMode::Dark);
        CC_CHECK(state.store.settings().compactWidth == 350);

        Controller ctrl(state, bridge.makeCallbacks());
        ctrl.setViewport(1200.0f, 1800.0f);

        auto clickId = [&](std::string_view id) {
            const auto tree = ctrl.layout();
            const auto* item = tree.findById(id);
            CC_CHECK(item != nullptr);
            const float cx = item->rect.x + item->rect.w * 0.5f;
            const float cy = item->rect.y + item->rect.h * 0.5f;
            CC_CHECK(ctrl.onPointerDown(cx, cy));
            CC_CHECK(ctrl.onPointerUp(cx, cy));
        };

        // 6a. Offline export via UI button
        clickId("btn_sys_backup_export");
        CC_CHECK(fs::is_regular_file(exportedFile));

        // 6b. Two-step factory reset: first click enters confirm state, Escape cancels without resetting
        clickId("btn_sys_factory_reset");
        CC_CHECK(state.confirmFactoryResetPending);
        CC_CHECK(state.store.settings().compactWidth == 350);
        CC_CHECK(ctrl.onKeyDown(KeyCode::Escape));
        CC_CHECK(!state.confirmFactoryResetPending);
        CC_CHECK(state.store.settings().compactWidth == 350);

        // 6c. Two-step factory reset confirmed offline -> resets settings & creates pre-reset backup
        clickId("btn_sys_factory_reset");
        CC_CHECK(state.confirmFactoryResetPending);
        clickId("btn_sys_factory_reset");
        CC_CHECK(!state.confirmFactoryResetPending);
        CC_CHECK(state.store.settings().compactWidth == 260);
        CC_CHECK(state.themeMode == ThemeMode::Light);
        CC_CHECK(state.autoBackupCount >= 1);
        CC_CHECK(!state.latestBackupTime.empty());
        CC_CHECK(reloadSettingsCalls == 0);

        // 6d. Switch to online mode and click Import -> restores exportedFile & triggers reloadSettings IPC
        onlineMode = true;
        clickId("btn_sys_backup_import");
        CC_CHECK(state.store.settings().compactWidth == 350);
        CC_CHECK(state.themeMode == ThemeMode::Dark);
        CC_CHECK(reloadSettingsCalls == 1);
        CC_CHECK(state.live.connected);

        // 6e. Online restore latest backup -> triggers reloadSettings IPC again
        clickId("btn_sys_backup_restore_latest");
        CC_CHECK(reloadSettingsCalls == 2);
        CC_CHECK(state.store.settings().compactWidth == 260);
    }

    // 7. en-US localization of backup validation errors & operation messages (zero CJK leakage)
    {
        const fs::path localesDir = locateRepoLocalesDir();
        CC_CHECK(!localesDir.empty());
        CC_CHECK(i18n::loadFromLocalesDir(localesDir));
        i18n::setLanguage("en-US");

        const auto checkEnglishText = [](const std::string& text) { return !text.empty() && !containsCjk(text); };

        CC_CHECK(checkEnglishText(validateBackupJson("").error));
        CC_CHECK(checkEnglishText(validateBackupJson("{bad").error));
        CC_CHECK(checkEnglishText(validateBackupJson(R"({"unrelated":true})").error));
        CC_CHECK(checkEnglishText(validateBackupFile({}).error));
        CC_CHECK(checkEnglishText(validateBackupFile(root / "nonexistent_backup.json").error));

        JsonValue badVer = JsonValue::object();
        badVer.set("schemaVersion", 99);
        badVer.set("app", "DotIsle");
        badVer.set("files", JsonValue::object());
        badVer.set("checksum", std::string(64, '0'));
        const auto badVerRes = validateBackupJson(stringifyJson(badVer));
        CC_CHECK(!badVerRes.valid && checkEnglishText(badVerRes.error));
        CC_CHECK(badVerRes.error.find("99") != std::string::npos);

        JsonValue evilFiles = JsonValue::object();
        evilFiles.set("settings.json", JsonValue::object());
        evilFiles.set("../escape.json", JsonValue::object());
        JsonValue evilEnv = JsonValue::object();
        evilEnv.set("schemaVersion", 1);
        evilEnv.set("app", "DotIsle");
        evilEnv.set("files", evilFiles);
        evilEnv.set("checksum", sha256Hex(stringifyJson(evilFiles, false)));
        const auto evilRes = validateBackupJson(stringifyJson(evilEnv));
        CC_CHECK(!evilRes.valid && checkEnglishText(evilRes.error));
        CC_CHECK(evilRes.error.find("../escape.json") != std::string::npos);

        const fs::path enDataDir = root / "en_us_backup_case";
        fs::create_directories(enDataDir, ec);
        SettingsStore enStore{};
        enStore.settings().language = "en-US";
        enStore.settings().compactWidth = 310;
        CC_CHECK(enStore.saveToFile(enDataDir / "settings.json"));

        // Empty dataDir / targetPath error messages
        CC_CHECK(checkEnglishText(exportConfigBackup({}, root / "x.json").error));
        CC_CHECK(checkEnglishText(exportConfigBackup(enDataDir, {}).error));
        CC_CHECK(checkEnglishText(createAutoBackup({}, "pre-import").error));
        CC_CHECK(checkEnglishText(importConfigBackup({}, root / "x.json", enStore).error));
        CC_CHECK(checkEnglishText(resetConfigToDefaults({}, enStore).error));
        CC_CHECK(checkEnglishText(restoreLatestBackup({}, enStore).error));
        CC_CHECK(checkEnglishText(restoreLatestBackup(enDataDir, enStore).error));

        // Export -> Reset -> Import -> RestoreLatest success messages
        const fs::path enExportPath = root / "en-manual-export.json";
        const auto expRes = exportConfigBackup(enDataDir, enExportPath, &enStore);
        CC_CHECK(expRes.success && checkEnglishText(expRes.message));
        CC_CHECK(expRes.message.find("en-manual-export.json") != std::string::npos);

        const auto resetRes = resetConfigToDefaults(enDataDir, enStore);
        CC_CHECK(resetRes.success && checkEnglishText(resetRes.message));

        const auto impRes = importConfigBackup(enDataDir, enExportPath, enStore);
        CC_CHECK(impRes.success && checkEnglishText(impRes.message));

        const auto restoreRes = restoreLatestBackup(enDataDir, enStore);
        CC_CHECK(restoreRes.success && checkEnglishText(restoreRes.message));

        i18n::setLanguage("zh-CN");
    }

    fs::remove_all(root, ec);
    std::cout << "config_backup_test passed\n";
    return 0;
}
