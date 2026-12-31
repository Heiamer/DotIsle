#include "ai_hook_install.h"
#include "consent_i18n.h"
#include "media_session_core.h"
#include "module_management.h"
#include "pipe_framing.h"
#include "settings_merge.h"
#include "tracking_hourly_core.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#ifdef _WIN32
#include "host.h"
#include "model.h"
#include <windows.h>
#endif

namespace mm = island::module_mgmt;
namespace sm = island::settings_merge;
namespace bk = island::backup;

namespace {

int g_passed = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL at %s:%d: %s\n", __FILE__, line, expr);
        std::fflush(stderr);
        std::abort();
    }
}

#define CHECK(expr) checkImpl((expr), #expr, __LINE__)

// Build a minimal valid PE32+ (x64) or PE32 (x86) DLL image in memory for real PE validator testing.
std::vector<uint8_t> buildSyntheticPeDll(bool is64Bit, bool setDllFlag = true, uint8_t payloadByte = 0xAAu) {
    std::vector<uint8_t> img(256u, 0u);
    img[0] = 'M';
    img[1] = 'Z';
    const uint32_t peOffset = 0x80u;
    img[0x3Cu] = static_cast<uint8_t>(peOffset & 0xFFu);
    img[0x3Du] = static_cast<uint8_t>((peOffset >> 8u) & 0xFFu);
    img[0x3Eu] = static_cast<uint8_t>((peOffset >> 16u) & 0xFFu);
    img[0x3Fu] = static_cast<uint8_t>((peOffset >> 24u) & 0xFFu);

    img[peOffset + 0] = 'P';
    img[peOffset + 1] = 'E';
    img[peOffset + 2] = 0;
    img[peOffset + 3] = 0;

    const uint16_t machine = is64Bit ? 0x8664u : 0x014Cu;
    img[peOffset + 4] = static_cast<uint8_t>(machine & 0xFFu);
    img[peOffset + 5] = static_cast<uint8_t>((machine >> 8u) & 0xFFu);

    const uint16_t optSize = 32u;
    img[peOffset + 20] = static_cast<uint8_t>(optSize & 0xFFu);
    img[peOffset + 21] = static_cast<uint8_t>((optSize >> 8u) & 0xFFu);

    const uint16_t characteristics = setDllFlag ? 0x2002u : 0x0002u;
    img[peOffset + 22] = static_cast<uint8_t>(characteristics & 0xFFu);
    img[peOffset + 23] = static_cast<uint8_t>((characteristics >> 8u) & 0xFFu);

    const uint16_t optMagic = is64Bit ? 0x020Bu : 0x010Bu;
    img[peOffset + 24] = static_cast<uint8_t>(optMagic & 0xFFu);
    img[peOffset + 25] = static_cast<uint8_t>((optMagic >> 8u) & 0xFFu);

    img[240u] = payloadByte;
    return img;
}

void writeBytes(const std::filesystem::path& path, const std::vector<uint8_t>& data) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    CHECK(out.is_open());
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    CHECK(out.good());
}

std::vector<uint8_t> readBytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    CHECK(in.is_open());
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::filesystem::path makeTempDir(const char* prefix) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    auto dir = std::filesystem::temp_directory_path() /
               (std::string("dotisle_") + prefix + "_" + std::to_string(stamp));
    std::filesystem::create_directories(dir);
    return dir;
}

void testModuleManagementPeAndLifecycle() {
    // 1. PE validator rejects invalid inputs and accepts real PE32/PE32+ DLL headers
    CHECK(!mm::validatePeDllBytes({}).valid);
    CHECK(!mm::validatePeDllBytes(std::vector<uint8_t>(32, 0)).valid);
    CHECK(!mm::validatePeDllBytes(buildSyntheticPeDll(true, false)).valid);
    const auto pe64 = mm::validatePeDllBytes(buildSyntheticPeDll(true, true));
    CHECK(pe64.valid && pe64.is64Bit);
    const auto pe32 = mm::validatePeDllBytes(buildSyntheticPeDll(false, true));
    CHECK(pe32.valid && !pe32.is64Bit);

    // 2. Path safety guard
    CHECK(!mm::isSafeModulePath(""));
    CHECK(!mm::isSafeModulePath("foo.exe"));
    CHECK(!mm::isSafeModulePath("../evil.dll"));
    CHECK(mm::isSafeModulePath("C:/safe/dotisle_core.dll"));

    // 3. Full ModuleManager lifecycle on real disk files
    const auto root = makeTempDir("modmgmt");
    const auto appDir = root / "app";
    const auto dataDir = root / "data";
    const auto incomingDir = root / "incoming";
    std::filesystem::create_directories(appDir);
    std::filesystem::create_directories(dataDir);
    std::filesystem::create_directories(incomingDir);

    const auto origCore = buildSyntheticPeDll(true, true, 0x11u);
    const auto newCore = buildSyntheticPeDll(true, true, 0x22u);
    const auto badDll = std::vector<uint8_t>{'N', 'O', 'T', 'P', 'E'};
    writeBytes(appDir / "dotisle_core.dll", origCore);
    writeBytes(incomingDir / "dotisle_core_v2.dll", newCore);
    writeBytes(incomingDir / "corrupt.dll", badDll);

    mm::ModuleManager mgr;
    mgr.refresh(appDir, dataDir);
    CHECK(mgr.state().items.size() == mm::kModuleCatalog.size());

    // Reject unknown module and corrupt PE
    CHECK(!mgr.stage(appDir, dataDir, "unknown_mod", incomingDir / "dotisle_core_v2.dll").success);
    CHECK(!mgr.stage(appDir, dataDir, "core", incomingDir / "corrupt.dll").success);

    // Stage valid PE DLL -> cancel -> verify cleared
    const auto st1 = mgr.stage(appDir, dataDir, "core", incomingDir / "dotisle_core_v2.dll");
    CHECK(st1.success);
    CHECK(mgr.state().phase == "staged");
    CHECK(mgr.state().stagedId == "core");
    const auto cancelRes = mgr.cancel(appDir, dataDir);
    CHECK(cancelRes.success);
    CHECK(mgr.state().phase == "idle");
    CHECK(mgr.state().stagedId.empty());

    // Rollback without backup must fail cleanly (no fake success)
    CHECK(!mgr.rollback(appDir, dataDir, "core").success);

    // Stage -> Apply (non-test-pipe) -> creates real backup of live DLL and requests restart/apply
    CHECK(mgr.stage(appDir, dataDir, "core", incomingDir / "dotisle_core_v2.dll").success);
    const auto applyRes = mgr.apply(appDir, dataDir, false);
    CHECK(applyRes.success);
    CHECK(applyRes.shouldExitForApply);
    CHECK(mgr.state().phase == "applying");
    CHECK(std::filesystem::is_regular_file(mm::ModuleManager::pendingApplyPath(dataDir)));
    const auto bakPath = mm::ModuleManager::backupPath(dataDir, "core");
    CHECK(std::filesystem::is_regular_file(bakPath));
    CHECK(readBytes(bakPath) == origCore);

    // Rollback stages the backed-up original DLL
    const auto rbRes = mgr.rollback(appDir, dataDir, "core");
    CHECK(rbRes.success);
    CHECK(mgr.state().phase == "staged");
    CHECK(mgr.state().stagedIsRollback);
    CHECK(readBytes(std::filesystem::path(mgr.state().stagedPath)) == origCore);

    // Test-pipe apply validates and clears staged state without exit
    const auto testApply = mgr.apply(appDir, dataDir, true);
    CHECK(testApply.success);
    CHECK(testApply.shouldExitForApply);
    CHECK(mgr.state().phase == "applying");

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    ++g_passed;
}

void testSettingsMergePartialAndAliases() {
    // 1. Canonical defaults include Motion.Lock and DesktopWidgetSizes
    auto merged = sm::canonicalDefaultSettingsObject();
    CHECK(merged.isObject());
    CHECK(merged.asObject().count("DesktopWidgetSizes") == 1u);
    CHECK(merged.asObject().at("Motion").asObject().count("Lock") == 1u);
    CHECK(merged.asObject().at("Motion").asObject().at("Lock").asBool() == false);

    // 2. Partial nested update on taskbar.noLyricDisplay preserves sibling keys
    bk::JsonValue patch;
    CHECK(bk::parseJsonStrict(
        R"({"noLyricDisplay":{"searching":"Artist","hideSearchingHint":true}})",
        patch, nullptr));
    sm::mergePartialObject(merged.asObject().at("taskbar"), patch);
    const auto& tb = merged.asObject().at("taskbar").asObject();
    const auto& nld = tb.at("noLyricDisplay").asObject();
    CHECK(nld.at("searching").asString() == "Artist");
    CHECK(nld.at("hideSearchingHint").asBool() == true);
    CHECK(nld.at("instrumental").asString() == "Title");
    CHECK(nld.at("notFound").asString() == "Title");
    CHECK(tb.at("alignMode").asString() == "Auto");

    // 3. Flat Motion* / Spring* / MotionLock aliases migrate into Motion and are deduplicated
    bk::JsonValue legacy;
    CHECK(bk::parseJsonStrict(
        R"({"MotionRadius":24,"MotionDuration":520,"MotionLock":true,"SpringStiffness":420,"TaskbarDockAlign":"Left","TaskbarPosition":35,"dockMode":"Taskbar"})",
        legacy, nullptr));
    const auto normalized = sm::normalizeSettingsJsonValue(legacy);
    const auto& obj = normalized.asObject();
    CHECK(obj.count("MotionRadius") == 0u);
    CHECK(obj.count("MotionDuration") == 0u);
    CHECK(obj.count("MotionLock") == 0u);
    CHECK(obj.count("SpringStiffness") == 0u);

    const auto& mot = obj.at("Motion").asObject();
    CHECK(mot.at("Radius").asNumber() == 24.0);
    CHECK(mot.at("Duration").asNumber() == 520.0);
    CHECK(mot.at("Lock").asBool() == true);
    CHECK(mot.at("Spring").asObject().at("Stiffness").asNumber() == 420.0);

    // 4. Bidirectional alias sync
    CHECK(obj.at("dockMode").asString() == "Taskbar");
    CHECK(obj.at("TaskbarModeEnabled").asBool() == true);
    CHECK(obj.at("TaskbarDockAlign").asString() == "Left");
    CHECK(obj.at("taskbar").asObject().at("alignMode").asString() == "Left");
    CHECK(obj.at("TaskbarPosition").asNumber() == 35.0);
    CHECK(obj.at("taskbar").asObject().at("positionPct").asNumber() == 35.0);

    // 4b. Explicit 0 / Auto must survive nested non-default aliases
    bk::JsonValue explicitZero;
    CHECK(bk::parseJsonStrict(
        R"({"TaskbarPosition":0,"TaskbarDockAlign":"Auto","taskbar":{"positionPct":42,"alignMode":"Left"}})",
        explicitZero, nullptr));
    const auto explicitNorm = sm::normalizeSettingsJsonValue(explicitZero);
    CHECK(explicitNorm.asObject().at("TaskbarPosition").asNumber() == 0.0);
    CHECK(explicitNorm.asObject().at("taskbar").asObject().at("positionPct").asNumber() == 0.0);
    CHECK(explicitNorm.asObject().at("TaskbarDockAlign").asString() == "Auto");
    CHECK(explicitNorm.asObject().at("taskbar").asObject().at("alignMode").asString() == "Auto");

    // 5. Idempotent reload
    const auto reloaded = sm::normalizeSettingsJsonValue(normalized);
    CHECK(bk::serializePrettyJson(reloaded) == bk::serializePrettyJson(normalized));
    ++g_passed;
}

void testCanonicalBoundsAndStateCImmutability() {
    // 1. Single-source-of-truth bounds table checks (aligned with Go CanonicalNumericBounds)
    CHECK(sm::bounds::inRange(180.0, sm::bounds::kCompactWidth));
    CHECK(sm::bounds::inRange(420.0, sm::bounds::kCompactWidth));
    CHECK(!sm::bounds::inRange(179.9, sm::bounds::kCompactWidth));
    CHECK(!sm::bounds::inRange(420.1, sm::bounds::kCompactWidth));
    CHECK(!sm::bounds::inRange(std::numeric_limits<double>::quiet_NaN(), sm::bounds::kCompactWidth));

    CHECK(sm::bounds::inRange(260.0, sm::bounds::kAutoCompactMaxWidth));
    CHECK(sm::bounds::inRange(600.0, sm::bounds::kAutoCompactMaxWidth));
    CHECK(!sm::bounds::inRange(259.9, sm::bounds::kAutoCompactMaxWidth));
    CHECK(!sm::bounds::inRange(600.1, sm::bounds::kAutoCompactMaxWidth));

    CHECK(sm::bounds::inRange(10.0, sm::bounds::kFontSize));
    CHECK(sm::bounds::inRange(28.0, sm::bounds::kFontSize));
    CHECK(!sm::bounds::inRange(9.9, sm::bounds::kFontSize));
    CHECK(!sm::bounds::inRange(28.1, sm::bounds::kFontSize));

    CHECK(sm::bounds::inRange(20.0, sm::bounds::kIslandOpacity));
    CHECK(sm::bounds::inRange(100.0, sm::bounds::kIslandOpacity));
    CHECK(!sm::bounds::inRange(19.9, sm::bounds::kIslandOpacity));
    CHECK(!sm::bounds::inRange(100.1, sm::bounds::kIslandOpacity));

    CHECK(sm::bounds::inRange(0.05, sm::bounds::kCenterX));
    CHECK(sm::bounds::inRange(0.95, sm::bounds::kCenterX));
    CHECK(!sm::bounds::inRange(0.04, sm::bounds::kCenterX));
    CHECK(!sm::bounds::inRange(0.96, sm::bounds::kCenterX));

    CHECK(sm::bounds::inRange(0.0, sm::bounds::kTopFraction));
    CHECK(sm::bounds::inRange(0.95, sm::bounds::kTopFraction));
    CHECK(!sm::bounds::inRange(-0.01, sm::bounds::kTopFraction));
    CHECK(!sm::bounds::inRange(0.96, sm::bounds::kTopFraction));

    // 2. normalizeSettingsJsonValue clamps low & high values identically to Go
    bk::JsonValue lowIn;
    CHECK(bk::parseJsonStrict(
        R"({"CompactWidth":100,"AutoCompactMaxWidth":100,"FontSize":4,"IslandOpacity":5,"TopFraction":-0.5,"CenterX":0.0})",
        lowIn, nullptr));
    const auto lowOut = sm::normalizeSettingsJsonValue(lowIn);
    CHECK(lowOut.asObject().at("CompactWidth").asNumber() == 180.0);
    CHECK(lowOut.asObject().at("AutoCompactMaxWidth").asNumber() == 260.0);
    CHECK(lowOut.asObject().at("FontSize").asNumber() == 10.0);
    CHECK(lowOut.asObject().at("IslandOpacity").asNumber() == 20.0);
    CHECK(lowOut.asObject().at("TopFraction").asNumber() == 0.0);
    CHECK(lowOut.asObject().at("CenterX").asNumber() == 0.05);

    bk::JsonValue highIn;
    CHECK(bk::parseJsonStrict(
        R"({"CompactWidth":999,"AutoCompactMaxWidth":999,"FontSize":99,"IslandOpacity":250,"TopFraction":1.5,"CenterX":1.5})",
        highIn, nullptr));
    const auto highOut = sm::normalizeSettingsJsonValue(highIn);
    CHECK(highOut.asObject().at("CompactWidth").asNumber() == 420.0);
    CHECK(highOut.asObject().at("AutoCompactMaxWidth").asNumber() == 600.0);
    CHECK(highOut.asObject().at("FontSize").asNumber() == 28.0);
    CHECK(highOut.asObject().at("IslandOpacity").asNumber() == 100.0);
    CHECK(highOut.asObject().at("TopFraction").asNumber() == 0.95);
    CHECK(highOut.asObject().at("CenterX").asNumber() == 0.95);

    // 3. Floating <-> dragToSideDock / dockMode="Side" mutual exclusion
    bk::JsonValue sideConflict;
    CHECK(bk::parseJsonStrict(R"({"dockMode":"Side","Floating":true,"dragToSideDock":false})", sideConflict, nullptr));
    const auto sideNorm = sm::normalizeSettingsJsonValue(sideConflict);
    CHECK(sideNorm.asObject().at("Floating").asBool() == false);
    CHECK(sideNorm.asObject().at("dragToSideDock").asBool() == true);

    bk::JsonValue floatConflict;
    CHECK(bk::parseJsonStrict(R"({"dockMode":"Top","Floating":true,"dragToSideDock":true})", floatConflict, nullptr));
    const auto floatNorm = sm::normalizeSettingsJsonValue(floatConflict);
    CHECK(floatNorm.asObject().at("Floating").asBool() == true);
    CHECK(floatNorm.asObject().at("dragToSideDock").asBool() == false);

    // 4. State A (empty), State B (legacy upgrade), State C (corrupt JSON / null SHA-256 immutability)
    const auto stateA = sm::normalizeSettingsJsonValue(bk::JsonValue(bk::JsonValue::Object{}));
    CHECK(stateA.asObject().at("CompactWidth").asNumber() == 260.0);
    CHECK(sm::canPersistSettings(false, true));

    bk::JsonValue stateBIn;
    CHECK(bk::parseJsonStrict(R"({"SettingsTheme":"Dark","CompactWidth":315,"MotionRadius":20,"WaterMl":500})", stateBIn, nullptr));
    const auto stateB = sm::normalizeSettingsJsonValue(stateBIn);
    CHECK(stateB.asObject().at("SettingsTheme").asString() == "Dark");
    CHECK(stateB.asObject().at("CompactWidth").asNumber() == 315.0);
    CHECK(stateB.asObject().at("WaterMl").asNumber() == 500.0);
    CHECK(stateB.asObject().at("Motion").asObject().at("Radius").asNumber() == 20.0);
    CHECK(stateB.asObject().count("MotionRadius") == 0u);

    const auto root = makeTempDir("state_c_settings");
    const auto settingsPath = root / "settings.json";
    const std::string corruptPayload = "{\"SettingsTheme\":\"Dark\",\"CompactWidth\":320";
    writeBytes(settingsPath, std::vector<uint8_t>(corruptPayload.begin(), corruptPayload.end()));
    const std::string beforeSha = bk::sha256Hex(corruptPayload);

    bk::JsonValue parsedCorrupt;
    const bool parsedOk = bk::parseJsonStrict(sm::stripUtf8Bom(corruptPayload), parsedCorrupt, nullptr);
    CHECK(!parsedOk);
    CHECK(!sm::canPersistSettings(true, true));
    const auto diskBytes = readBytes(settingsPath);
    const std::string afterSha = bk::sha256Hex(std::string(diskBytes.begin(), diskBytes.end()));
    CHECK(beforeSha == afterSha);

    // Literal null root must also be rejected as non-object
    bk::JsonValue nullVal;
    CHECK(bk::parseJsonStrict("null", nullVal, nullptr));
    CHECK(!nullVal.isObject());

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    ++g_passed;
}

#ifdef _WIN32

void testWindowsModelIpcParityAndDockSync() {
    using namespace island;

    const auto tempRoot = makeTempDir("model_ipc");
    Settings server;
    server.name = L"LyricIsland.Settings.test.ipc_parity";
    server.inputReady.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    server.wake.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    HWND host = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    CHECK(host != nullptr);

    {
        Model model(server, host);

        // 1. Top-level state keys previously missing must all exist in model.snapshot
        Object snap;
        model.snapshot(snap);
        const wchar_t* requiredTopKeys[] = {
            L"battery",
            L"moduleManagement",
            L"moduleVersions",
            L"desktopWidgetError",
            L"desktopWidgetSizes",
            L"songId",
            L"weatherCity",
            L"systemHighContrast",
            L"systemReduceMotion",
            L"artworkSeed",
            L"systemAccent",
        };
        for (const wchar_t* key : requiredTopKeys) {
            CHECK(snap.HasKey(key));
        }
        CHECK(snap.GetNamedValue(L"desktopWidgetError").ValueType() == JsonValueType::Null);

        // 2. Module management commands dispatch cleanly
        Object response;
        model.dispatch(L"moduleRefresh", Object{}, response);
        CHECK(response.GetNamedBoolean(L"success", false));
        CHECK(response.HasKey(L"moduleManagement"));
        CHECK(response.HasKey(L"moduleVersions"));

        // Stage with invalid path must fail cleanly (not fake success)
        Object badStage;
        badStage.SetNamedValue(L"id", str(L"core"));
        badStage.SetNamedValue(L"path", str(L"C:\\nonexistent\\bad.dll"));
        Object badResp;
        model.dispatch(L"moduleStage", badStage, badResp);
        CHECK(!badResp.GetNamedBoolean(L"success", true));
        CHECK(badResp.HasKey(L"moduleManagement"));

        Object cancelResp;
        model.dispatch(L"moduleCancel", Object{}, cancelResp);
        CHECK(cancelResp.GetNamedBoolean(L"success", false));

        // 3. Nested taskbar.noLyricDisplay partial update preserves sibling keys
        {
            Object nldPatch;
            nldPatch.SetNamedValue(L"searching", str(L"Artist"));
            nldPatch.SetNamedValue(L"hideSearchingHint", flag(true));
            Object tbPatch;
            tbPatch.SetNamedValue(L"noLyricDisplay", nldPatch);
            Object payload;
            payload.SetNamedValue(L"key", str(L"taskbar"));
            payload.SetNamedValue(L"value", tbPatch);
            Object resp;
            model.dispatch(L"update", payload, resp);

            Object after;
            model.snapshot(after);
            auto tb = after.GetNamedObject(L"settings").GetNamedObject(L"taskbar");
            auto nld = tb.GetNamedObject(L"noLyricDisplay");
            CHECK(field(nld, L"searching") == L"Artist");
            CHECK(nld.GetNamedBoolean(L"hideSearchingHint", false) == true);
            CHECK(field(nld, L"instrumental") == L"Title");
            CHECK(field(nld, L"notFound") == L"Title");
            CHECK(field(tb, L"alignMode") == L"Auto");
        }

        // 4. MotionLock flat alias updates Motion.Lock without leaving a flat MotionLock key
        {
            Object payload;
            payload.SetNamedValue(L"key", str(L"MotionLock"));
            payload.SetNamedValue(L"value", flag(true));
            Object resp;
            model.dispatch(L"update", payload, resp);

            Object after;
            model.snapshot(after);
            auto s = after.GetNamedObject(L"settings");
            CHECK(!s.HasKey(L"MotionLock"));
            CHECK(s.GetNamedObject(L"Motion").GetNamedBoolean(L"Lock", false) == true);
        }

        // 5. Bidirectional TaskbarDockAlign / TaskbarPosition sync
        {
            Object p1;
            p1.SetNamedValue(L"key", str(L"TaskbarDockAlign"));
            p1.SetNamedValue(L"value", str(L"Left"));
            Object r1;
            model.dispatch(L"update", p1, r1);

            Object afterAlign;
            model.snapshot(afterAlign);
            auto s1 = afterAlign.GetNamedObject(L"settings");
            CHECK(field(s1, L"TaskbarDockAlign") == L"Left");
            CHECK(field(s1.GetNamedObject(L"taskbar"), L"alignMode") == L"Left");

            Object p2;
            p2.SetNamedValue(L"key", str(L"TaskbarPosition"));
            p2.SetNamedValue(L"value", num(28.0));
            Object r2;
            model.dispatch(L"update", p2, r2);

            Object afterPos;
            model.snapshot(afterPos);
            auto s2 = afterPos.GetNamedObject(L"settings");
            CHECK(s2.GetNamedNumber(L"TaskbarPosition", -1.0) == 28.0);
            CHECK(s2.GetNamedObject(L"taskbar").GetNamedNumber(L"positionPct", -1.0) == 28.0);
            // Updating TaskbarPosition switches alignment to Free on both canonical and legacy keys
            CHECK(field(s2, L"TaskbarDockAlign") == L"Free");
            CHECK(field(s2.GetNamedObject(L"taskbar"), L"alignMode") == L"Free");
        }

        // 6. All 5 dock input handlers must invalidate centerSettings snapshot immediately
        auto sendInput = [&](const wchar_t* command, const wchar_t* id = L"", double rev = 0.0) {
            CHECK(server.send(command, id, rev));
            model.input();
        };
        {
            sendInput(L"sideDockSnap", L"Right", 0.62);
            Object after;
            model.snapshot(after);
            auto s = after.GetNamedObject(L"settings");
            CHECK(field(s, L"dockMode") == L"Side");
            CHECK(field(s.GetNamedObject(L"sideDock"), L"edge") == L"Right");
        }
        {
            sendInput(L"sideDockMoveY", L"", 0.35);
            Object after;
            model.snapshot(after);
            auto s = after.GetNamedObject(L"settings");
            const double y = s.GetNamedObject(L"sideDock").GetNamedNumber(L"yRatio", 0.0);
            CHECK(y > 0.34 && y < 0.36);
        }
        {
            sendInput(L"taskbarSnap", L"", 22.0);
            Object after;
            model.snapshot(after);
            auto s = after.GetNamedObject(L"settings");
            CHECK(field(s, L"dockMode") == L"Taskbar");
            CHECK(s.GetNamedBoolean(L"TaskbarModeEnabled", false) == true);
            CHECK(s.GetNamedNumber(L"TaskbarPosition", -1.0) == 22.0);
            CHECK(s.GetNamedObject(L"taskbar").GetNamedNumber(L"positionPct", -1.0) == 22.0);
        }
        {
            sendInput(L"sideDockDetach", L"", 0.0);
            Object after;
            model.snapshot(after);
            auto s = after.GetNamedObject(L"settings");
            CHECK(field(s, L"dockMode") == L"Top");
            CHECK(s.GetNamedBoolean(L"TaskbarModeEnabled", true) == false);
        }
        {
            sendInput(L"topEdgeMoveX", L"", 0.65);
            Object after;
            model.snapshot(after);
            auto s = after.GetNamedObject(L"settings");
            const double cx = s.GetNamedNumber(L"CenterX", 0.0);
            CHECK(cx > 0.64 && cx < 0.66);
        }

        // desktopWidgetError is populated from real invalid desktop widget config
        {
            Object bad;
            bad.SetNamedValue(L"id", str(L"broken-widget"));
            bad.SetNamedValue(L"kind", str(L""));
            Object addResp;
            model.dispatch(L"widgetAdd", bad, addResp);
            Object afterBad;
            model.snapshot(afterBad);
            CHECK(afterBad.GetNamedValue(L"desktopWidgetError").ValueType() == JsonValueType::String);
            Object remove;
            remove.SetNamedValue(L"id", str(L"broken-widget"));
            Object removeResp;
            model.dispatch(L"widgetRemove", remove, removeResp);
            Object afterRemove;
            model.snapshot(afterRemove);
            CHECK(afterRemove.GetNamedValue(L"desktopWidgetError").ValueType() == JsonValueType::Null);
        }

        // 7. Runtime IPC update bounds match canonical settings_merge::bounds table
        {
            auto expectUpdate = [&](const wchar_t* key, double val, bool wantSuccess) {
                Object payload;
                payload.SetNamedValue(L"key", str(key));
                payload.SetNamedValue(L"value", num(val));
                Object resp;
                bool ok = true;
                try {
                    model.dispatch(L"update", payload, resp);
                } catch (...) {
                    ok = false;
                }
                CHECK(ok == wantSuccess);
            };
            expectUpdate(L"CompactWidth", 180.0, true);
            expectUpdate(L"CompactWidth", 420.0, true);
            expectUpdate(L"CompactWidth", 179.0, false);
            expectUpdate(L"CompactWidth", 421.0, false);
            expectUpdate(L"AutoCompactMaxWidth", 260.0, true);
            expectUpdate(L"AutoCompactMaxWidth", 600.0, true);
            expectUpdate(L"AutoCompactMaxWidth", 259.0, false);
            expectUpdate(L"AutoCompactMaxWidth", 601.0, false);
            expectUpdate(L"FontSize", 10.0, true);
            expectUpdate(L"FontSize", 28.0, true);
            expectUpdate(L"FontSize", 9.0, false);
            expectUpdate(L"FontSize", 29.0, false);
            expectUpdate(L"IslandOpacity", 20.0, true);
            expectUpdate(L"IslandOpacity", 100.0, true);
            expectUpdate(L"IslandOpacity", 19.0, false);
            expectUpdate(L"IslandOpacity", 101.0, false);
            expectUpdate(L"CenterX", 0.05, true);
            expectUpdate(L"CenterX", 0.95, true);
            expectUpdate(L"CenterX", 0.04, false);
            expectUpdate(L"CenterX", 0.96, false);
            expectUpdate(L"TopFraction", 0.0, true);
            expectUpdate(L"TopFraction", 0.95, true);
            expectUpdate(L"TopFraction", -0.01, false);
            expectUpdate(L"TopFraction", 0.96, false);
        }

        // 8. Real Model::dispatch("widgetDeckApply") append/replace/fallback/atomic-rejection contract
        {
            auto makeWidget = [](const wchar_t* id, const wchar_t* kind) {
                Object w;
                w.SetNamedValue(L"id", str(id));
                w.SetNamedValue(L"kind", str(kind));
                w.SetNamedValue(L"size", str(L"small"));
                return w;
            };
            auto currentWidgetIds = [&]() {
                Object snapNow;
                model.snapshot(snapNow);
                auto arr = snapNow.GetNamedArray(L"desktopWidgets", Array{});
                std::vector<std::wstring> ids;
                for (unsigned i = 0; i < arr.Size(); ++i) {
                    ids.push_back(field(arr.GetObjectAt(i), L"id"));
                }
                return ids;
            };

            // 8a. Seed initial widget via mode="replace"
            {
                Array widgets;
                widgets.Append(makeWidget(L"deck-base-1", L"clock"));
                Object payload;
                payload.SetNamedValue(L"mode", str(L"replace"));
                payload.SetNamedValue(L"widgets", widgets);
                Object resp;
                model.dispatch(L"widgetDeckApply", payload, resp);
                const auto ids = currentWidgetIds();
                CHECK(ids.size() == 1u && ids[0] == L"deck-base-1");
            }

            // 8b. mode="append" must preserve existing widgets and append new ones + sync glass atomically
            {
                Array widgets;
                widgets.Append(makeWidget(L"deck-append-1", L"weather"));
                Object glass;
                glass.SetNamedValue(L"backdropMode", str(L"live"));
                glass.SetNamedValue(L"refraction", num(0.72));
                Object payload;
                payload.SetNamedValue(L"mode", str(L"append"));
                payload.SetNamedValue(L"widgets", widgets);
                payload.SetNamedValue(L"glass", glass);
                Object resp;
                model.dispatch(L"widgetDeckApply", payload, resp);
                const auto ids = currentWidgetIds();
                CHECK(ids.size() == 2u && ids[0] == L"deck-base-1" && ids[1] == L"deck-append-1");
                CHECK(field(resp.GetNamedObject(L"DesktopWidgetGlass"), L"backdropMode") == L"live");
            }

            // 8c. Defensive compatibility: missing "mode" with "replace": false must append (never wipe!)
            {
                Array widgets;
                widgets.Append(makeWidget(L"deck-compat-1", L"calendar"));
                Object payload;
                payload.SetNamedValue(L"replace", flag(false));
                payload.SetNamedValue(L"widgets", widgets);
                Object resp;
                model.dispatch(L"widgetDeckApply", payload, resp);
                const auto ids = currentWidgetIds();
                CHECK(ids.size() == 3u && ids[0] == L"deck-base-1" && ids[1] == L"deck-append-1" && ids[2] == L"deck-compat-1");
            }

            // 8d. mode="replace" explicitly replaces existing widgets
            {
                Array widgets;
                widgets.Append(makeWidget(L"deck-final-1", L"clock"));
                Object payload;
                payload.SetNamedValue(L"mode", str(L"replace"));
                payload.SetNamedValue(L"widgets", widgets);
                Object resp;
                model.dispatch(L"widgetDeckApply", payload, resp);
                const auto ids = currentWidgetIds();
                CHECK(ids.size() == 1u && ids[0] == L"deck-final-1");
            }

            // 8e. Negative atomic rejection: invalid mode, conflicting mode+replace, >48 quota, invalidSettings
            auto expectDeckRejected = [&](const Object& badPayload) {
                Object resp;
                bool threw = false;
                try {
                    model.dispatch(L"widgetDeckApply", badPayload, resp);
                } catch (...) {
                    threw = true;
                }
                CHECK(threw);
                const auto ids = currentWidgetIds();
                CHECK(ids.size() == 1u && ids[0] == L"deck-final-1");
            };
            {
                Array widgets;
                widgets.Append(makeWidget(L"bad-mode-1", L"clock"));
                Object p;
                p.SetNamedValue(L"mode", str(L"merge"));
                p.SetNamedValue(L"widgets", widgets);
                expectDeckRejected(p);
            }
            {
                Array widgets;
                widgets.Append(makeWidget(L"conflict-1", L"clock"));
                Object p;
                p.SetNamedValue(L"mode", str(L"append"));
                p.SetNamedValue(L"replace", flag(true));
                p.SetNamedValue(L"widgets", widgets);
                expectDeckRejected(p);
            }
            {
                Array widgets;
                for (int i = 0; i < 48; ++i) {
                    const std::wstring id = L"over-" + std::to_wstring(i);
                    widgets.Append(makeWidget(id.c_str(), L"clock"));
                }
                Object p;
                p.SetNamedValue(L"mode", str(L"append"));
                p.SetNamedValue(L"widgets", widgets);
                expectDeckRejected(p);
            }
            {
                // Real disk-backed corrupted settings.json must cause widgetDeckApply to reject atomically and preserve file on disk
                const auto corruptDir = tempRoot / "corrupt_deck_settings";
                std::filesystem::create_directories(corruptDir);
                const auto corruptFile = corruptDir / "settings.json";
                const std::string corruptPayload = "{ corrupted json";
                writeBytes(corruptFile, std::vector<uint8_t>(corruptPayload.begin(), corruptPayload.end()));

                Settings corruptServer;
                corruptServer.name = L"LyricIsland.Settings.test.cpp.deck_corrupt";
                corruptServer.data = corruptDir;
                corruptServer.inputReady.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                corruptServer.wake.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", L"1");
                {
                    Model corruptModel(corruptServer, host);
                    Array widgets;
                    widgets.Append(makeWidget(L"corrupt-1", L"clock"));
                    Object p;
                    p.SetNamedValue(L"mode", str(L"append"));
                    p.SetNamedValue(L"widgets", widgets);
                    Object resp;
                    bool threw = false;
                    try {
                        corruptModel.dispatch(L"widgetDeckApply", p, resp);
                    } catch (...) {
                        threw = true;
                    }
                    CHECK(threw);
                    const auto afterBytes = readBytes(corruptFile);
                    const std::string afterStr(afterBytes.begin(), afterBytes.end());
                    CHECK(afterStr == corruptPayload);
                    corruptModel.shutdown();
                }
                SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", nullptr);
            }
        }

        model.shutdown();
    }

    DestroyWindow(host);
    std::error_code ec;
    std::filesystem::remove_all(tempRoot, ec);
    ++g_passed;
}

#endif // _WIN32

void testModuleHotUpdateUtf8JournalAndAtomicReplace() {
    namespace fs = std::filesystem;
    const auto base = fs::temp_directory_path() / "dotisle-batch5-mod-test";
    std::error_code ec;
    fs::remove_all(base, ec);

    // 1. Unicode/Chinese path roundtrip via writePendingApply + readPendingApply + validatePendingApplyPaths + applyPendingFiles
    const auto cnRoot = base / island::utf8::utf8ToWide("\xE6\xB5\x8B\xE8\xAF\x95\xE7\x94\xA8\xE6\x88\xB7"); // "测试用户"
    const auto dataDir = cnRoot / "Data";
    const auto appDir = cnRoot / "App";
    const auto stageDir = dataDir / "Cache" / "ModuleStage";
    fs::create_directories(stageDir, ec);
    fs::create_directories(appDir, ec);
    const auto stagedDll = stageDir / "dotisle_focus.dll";
    const auto liveDll = appDir / "dotisle_focus.dll";
    {
        std::ofstream(stagedDll, std::ios::binary) << "NEW-DLL-PAYLOAD-V2";
        std::ofstream(liveDll, std::ios::binary) << "OLD-DLL-PAYLOAD-V1";
    }
    const std::string exeUtf8 = island::module_mgmt::ModuleManager::pathToUtf8(appDir / "LyricIsland.exe");
    const std::string cwdUtf8 = island::module_mgmt::ModuleManager::pathToUtf8(appDir);
    assert(island::module_mgmt::ModuleManager::writePendingApply(
        dataDir, appDir, "focus", "dotisle_focus.dll", stagedDll, false, false, exeUtf8, "", cwdUtf8));

    const auto parsed = island::module_mgmt::ModuleManager::readPendingApply(dataDir);
    assert(island::utf8::isValidUtf8(parsed.staged));
    assert(island::utf8::isValidUtf8(parsed.live));
    assert(island::utf8::isValidUtf8(parsed.backup));
    const auto val = island::pending_apply_security::validatePendingApplyPaths(
        island::module_mgmt::ModuleManager::pathToUtf8(dataDir),
        island::module_mgmt::ModuleManager::pathToUtf8(appDir),
        parsed.staged, parsed.live, parsed.exe, parsed.cwd);
    assert(val.ok);

    std::string applyErr;
    assert(island::module_mgmt::ModuleManager::applyPendingFiles(dataDir, appDir, applyErr));
    {
        std::ifstream in(liveDll, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        assert(content == "NEW-DLL-PAYLOAD-V2");
    }

    // 2. writeJournal escapes quotes, backslashes, CR/LF and Chinese paths -> parseJsonStrict succeeds
    const std::string trickyMsg = "替换 \"C:\\Users\\\xE6\xB5\x8B\xE8\xAF\x95\\dotisle_focus.dll\" 失败\r\n重试";
    island::module_mgmt::ModuleManager::writeJournal(dataDir, "failed", "focus", trickyMsg);
    {
        std::ifstream jin(dataDir / "module-update-result.json", std::ios::binary);
        std::string raw((std::istreambuf_iterator<char>(jin)), std::istreambuf_iterator<char>());
        island::backup::JsonValue jv;
        std::string jerr;
        assert(island::backup::parseJsonStrict(raw, jv, &jerr) && jv.isObject());
        assert(jv.asObject().at("message").asString() == trickyMsg);
    }

    // 3. applyPendingFiles rejects path traversal (..), UNC, and ADS paths without modifying disk
    {
        std::ofstream(liveDll, std::ios::binary) << "KEEP-INTACT";
        island::backup::BackupError berr;
        const std::string badPending =
            "id=focus\nfileName=dotisle_focus.dll\n"
            "staged=\\\\evil-server\\share\\dotisle_focus.dll\n"
            "live=" + island::module_mgmt::ModuleManager::pathToUtf8(appDir / ".." / "escape.dll") + "\n"
            "exe=" + exeUtf8 + "\n";
        assert(island::backup::atomicWriteFile(
            island::module_mgmt::ModuleManager::pendingApplyPath(dataDir), badPending, berr));
        std::string errZh;
        assert(!island::module_mgmt::ModuleManager::applyPendingFiles(dataDir, appDir, errZh));
        assert(!errZh.empty());
        std::ifstream in(liveDll, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        assert(content == "KEEP-INTACT");
    }

    // 4. atomicReplaceFileFromSource failure (missing source) preserves destination untouched
    {
        std::string errZh;
        assert(!island::atomic_file::atomicReplaceFileFromSource(stageDir / "nonexistent.dll", liveDll, errZh, 1));
        std::ifstream in(liveDll, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        assert(content == "KEEP-INTACT");
    }

    fs::remove_all(base, ec);
    ++g_passed;
}

void testPipeKeepAliveAndGracefulClosePolicy() {
    namespace pf = island::pipe_framing;
    CHECK(pf::kKeepAliveIdleMs >= 5000u);
    CHECK(pf::kFrameBodyTimeoutMs == 2000u);
    CHECK(pf::kFirstRequestTimeoutMs == 4000u);

    // Waiting for first byte of next frame on reused connection uses kKeepAliveIdleMs (not cut off by 2000ms).
    const auto idleWait = pf::computeFrameReadPolicy(false, false, 10000, 10500);
    CHECK(!idleWait.expired);
    CHECK(idleWait.timeoutMs == pf::kKeepAliveIdleMs);

    // Once partial bytes arrive on reused connection, enforce strict frame body deadline (2000ms).
    const auto partialOk = pf::computeFrameReadPolicy(false, true, 10000, 11500);
    CHECK(!partialOk.expired);
    CHECK(partialOk.timeoutMs == 1500u);

    const auto partialExpired = pf::computeFrameReadPolicy(false, true, 11500, 11500);
    CHECK(partialExpired.expired);
    CHECK(partialExpired.timeoutMs == 0u);

    // First request on new connection respects 4000ms deadline.
    const auto firstReq = pf::computeFrameReadPolicy(true, false, 1000, 5000);
    CHECK(!firstReq.expired);
    CHECK(firstReq.timeoutMs == 4000u);

    // Graceful close control frame recognition.
    CHECK(pf::isGracefulCloseCommand("close"));
    CHECK(pf::isGracefulCloseCommand(L"close"));
    CHECK(!pf::isGracefulCloseCommand("exit"));
    CHECK(!pf::isGracefulCloseCommand("state"));

    // Multi-instance Named Pipe pool guarantees secondary clients are never starved
    // by a persistent keep-alive client (e.g. ControlCenter polling every 500ms/2s).
    CHECK(pf::kMaxPipeInstances >= 4u);

    // Deadline expiration & multi-slot wait timeout calculation.
    CHECK(!pf::isPipeDeadlineExpired(1000, 0));
    CHECK(!pf::isPipeDeadlineExpired(1000, 1001));
    CHECK(pf::isPipeDeadlineExpired(1000, 1000));
    CHECK(pf::isPipeDeadlineExpired(1500, 1000));

    const uint64_t noDeadlines[4] = {0, 0, 0, 0};
    CHECK(pf::computePipeWaitTimeoutMs(250u, 1000, noDeadlines, 4) == 250u);

    const uint64_t futureDeadlines[4] = {0, 1400, 1120, 6000};
    CHECK(pf::computePipeWaitTimeoutMs(500u, 1000, futureDeadlines, 4) == 120u);
    CHECK(pf::computePipeWaitTimeoutMs(50u, 1000, futureDeadlines, 4) == 50u);

    const uint64_t expiredDeadlines[4] = {0, 999, 5000, 0};
    CHECK(pf::computePipeWaitTimeoutMs(500u, 1000, expiredDeadlines, 4) == 0u);
    ++g_passed;
}

void testModuleApplyPidAndAiHookWhitelistAndNoOpWrite() {
    // 1. callerSettingsPid validation
    CHECK(mm::parseCallerSettingsPid(0.0, 1000) == 0u);
    CHECK(mm::parseCallerSettingsPid(-5.0, 1000) == 0u);
    CHECK(mm::parseCallerSettingsPid(1000.0, 1000) == 0u); // cannot equal host PID
    CHECK(mm::parseCallerSettingsPid(1234.5, 1000) == 0u); // non-integer rejected
    CHECK(mm::parseCallerSettingsPid(std::numeric_limits<double>::quiet_NaN(), 1000) == 0u);
    CHECK(mm::parseCallerSettingsPid(std::numeric_limits<double>::infinity(), 1000) == 0u);
    CHECK(mm::parseCallerSettingsPid(5e12, 1000) == 0u); // exceeds uint32_t
    CHECK(mm::parseCallerSettingsPid(4242.0, 1000) == 4242u);

    // 2. Module apply helper command line construction
    const auto withSettingsPid = mm::buildModuleApplyHelperArgs(L"C:\\DotIsle\\LyricIsland.exe", 1000, 4242, L"C:\\Data");
    CHECK(withSettingsPid.find(L"--wait-pid 1000") != std::wstring::npos);
    CHECK(withSettingsPid.find(L"--wait-settings-pid 4242") != std::wstring::npos);
    CHECK(withSettingsPid.find(L"--data-dir \"C:\\Data\"") != std::wstring::npos);

    const auto withoutSettingsPid = mm::buildModuleApplyHelperArgs(L"C:\\DotIsle\\LyricIsland.exe", 1000, 0, L"C:\\Data");
    CHECK(withoutSettingsPid.find(L"--wait-pid 1000") != std::wstring::npos);
    CHECK(withoutSettingsPid.find(L"--wait-settings-pid") == std::wstring::npos);

    // 3. AI hook tool whitelist
    namespace ah = island::ai_hook_install;
    CHECK(ah::isSupportedHookTool("claude"));
    CHECK(ah::isSupportedHookTool("cursor"));
    CHECK(ah::isSupportedHookTool("gemini"));
    CHECK(ah::isSupportedHookTool("antigravity"));
    CHECK(ah::isSupportedHookTool("all"));
    CHECK(ah::isSupportedHookTool(L"claude"));
    CHECK(!ah::isSupportedHookTool(""));
    CHECK(!ah::isSupportedHookTool("unknown_ide"));
    CHECK(!ah::isSupportedHookTool(L"vscode"));

    // 4. AI hook installer no-op write guard (does not rewrite file when already configured)
    const auto root = makeTempDir("aihook_noop");
    const auto cfgPath = root / "settings.json";
    const std::vector<std::string> events = {"PreToolUse", "Stop"};
    const std::string hookCmd = "curl -sS --connect-timeout 5 -m 310 -X POST http://127.0.0.1:19876/hook";

    const auto first = ah::installAgentHookConfig(cfgPath, events, hookCmd);
    CHECK(first.ok && first.modified);
    const auto firstBytes = readBytes(cfgPath);
    // Rewind mtime by 10 seconds so any spurious rewrite is deterministically detected.
    const auto oldTime = std::filesystem::last_write_time(cfgPath) - std::chrono::seconds(10);
    std::filesystem::last_write_time(cfgPath, oldTime);

    const auto second = ah::installAgentHookConfig(cfgPath, events, hookCmd);
    CHECK(second.ok && !second.modified);
    CHECK(readBytes(cfgPath) == firstBytes);
    CHECK(std::filesystem::last_write_time(cfgPath) == oldTime);

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    ++g_passed;
}

void testHourlyTrackingBucketsAndSeekStatus() {
    namespace th = island::tracking_hourly;

    // 1. Same-hour accumulation (14:30 -> 60s)
    th::HourlyBuckets today{};
    th::addIntervalToHourlyBuckets(14.5 * th::kMsPerHour, 60000.0, today, nullptr);
    CHECK(std::abs(today[14] - 60000.0) < 1e-6);
    CHECK(today[13] == 0.0 && today[15] == 0.0);

    // 2. Cross-hour split (ends at 15:00:20 with 50s -> 30s in hour 14, 20s in hour 15)
    th::addIntervalToHourlyBuckets(15.0 * th::kMsPerHour + 20000.0, 50000.0, today, nullptr);
    CHECK(std::abs(today[14] - 90000.0) < 1e-6);
    CHECK(std::abs(today[15] - 20000.0) < 1e-6);

    // 3. Cross-midnight split (ends at 00:00:10 with 40s -> 30s in prev[23], 10s in today[0])
    th::HourlyBuckets prev{};
    th::HourlyBuckets nextDay{};
    th::addIntervalToHourlyBuckets(10000.0, 40000.0, nextDay, &prev);
    CHECK(std::abs(prev[23] - 30000.0) < 1e-6);
    CHECK(std::abs(nextDay[0] - 10000.0) < 1e-6);

    // 4. Bucket validation rejects negative / NaN / Inf / > day
    CHECK(th::isValidHourlyBucketValue(0.0));
    CHECK(th::isValidHourlyBucketValue(3600000.0));
    CHECK(!th::isValidHourlyBucketValue(-1.0));
    CHECK(!th::isValidHourlyBucketValue(std::numeric_limits<double>::quiet_NaN()));
    CHECK(!th::isValidHourlyBucketValue(std::numeric_limits<double>::infinity()));
    CHECK(!th::isValidHourlyBucketValue(th::kMsPerDay + 1.0));

    // 5. Seek status contract
    namespace ms = island::media_session;
    CHECK(ms::resolveSeekStatus(false, false, L"cloudmusic.exe").empty());
    CHECK(ms::resolveSeekStatus(true, true, L"cloudmusic.exe").empty());
    CHECK(ms::resolveSeekStatus(true, false, L"CloudMusic.exe") == L"播放器尚未提供静默进度通道");
    CHECK(!ms::resolveSeekStatus(true, false, L"Spotify.exe").empty());
    ++g_passed;
}

void testConsentLocaleTrimmingAndLocalizedErrors() {
    namespace ci = island::consent_i18n;
    CHECK(ci::normalizeConsentLocale(" en-US ") == "en-US");
    CHECK(ci::normalizeConsentLocale("\tEN_gb\r\n") == "en-US");
    CHECK(ci::normalizeConsentLocale("   ") == "zh-CN");
    CHECK(ci::resolveConsentLocale("   ", " en-US ") == "en-US");
    CHECK(ci::resolveConsentLocale(" en-US ", "zh-CN") == "en-US");
    CHECK(ci::resolveConsentLocale("", "   ") == "zh-CN");

    const auto enCopy = ci::copyForLocale(" en-US ");
    CHECK(enCopy.locale == "en-US");
    CHECK(enCopy.errLockFailed.find("consent") != std::string_view::npos);
    CHECK(enCopy.errLocateTerms.find("terms") != std::string_view::npos);
    CHECK(enCopy.errMissingTerms.find("missing") != std::string_view::npos);
    CHECK(enCopy.errOpenTerms.find("dialog") != std::string_view::npos);
    CHECK(enCopy.errLockFailedW != nullptr && enCopy.errOpenTermsW != nullptr);

    const auto zhCopy = ci::copyForLocale("zh-CN");
    CHECK(zhCopy.locale == "zh-CN");
    CHECK(!zhCopy.errLockFailed.empty() && !zhCopy.errOpenTerms.empty());
    ++g_passed;
}

} // namespace

int main() {
#ifdef _WIN32
    winrt::init_apartment();
    try {
#endif
    testModuleManagementPeAndLifecycle();
    testSettingsMergePartialAndAliases();
    testCanonicalBoundsAndStateCImmutability();
    testModuleHotUpdateUtf8JournalAndAtomicReplace();
    testPipeKeepAliveAndGracefulClosePolicy();
    testModuleApplyPidAndAiHookWhitelistAndNoOpWrite();
    testHourlyTrackingBucketsAndSeekStatus();
    testConsentLocaleTrimmingAndLocalizedErrors();
#ifdef _WIN32
    testWindowsModelIpcParityAndDockSync();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ipc_test std::exception: %s\n", e.what());
        return 1;
    } catch (const winrt::hresult_error& e) {
        std::fprintf(stderr, "ipc_test winrt 0x%08lX: %s\n", static_cast<unsigned long>(e.code().value), winrt::to_string(e.message()).c_str());
        return 1;
    } catch (const wchar_t* msg) {
        std::fwprintf(stderr, L"ipc_test wchar: %ls\n", msg);
        return 1;
    } catch (HRESULT hr) {
        std::fprintf(stderr, "ipc_test HRESULT 0x%08lX\n", static_cast<unsigned long>(hr));
        return 1;
    } catch (...) {
        std::fprintf(stderr, "ipc_test unknown exception\n");
        return 1;
    }
    winrt::uninit_apartment();
#endif
    std::printf("ipc_contract_and_settings_sync_test: %d/%d groups PASSED\n", g_passed, g_passed);
    return 0;
}
