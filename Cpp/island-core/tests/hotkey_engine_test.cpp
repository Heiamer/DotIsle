#include "hotkey_engine.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
      ++g_failures;                                                            \
    }                                                                          \
  } while (0)

using namespace island::hotkey_engine;

void testDefaultsAndMetadata() {
  const auto defs = HotkeyConfigMap::defaults();
  CHECK(defs.get(HotkeyAction::ToggleTier) == "Ctrl+Alt+F7");
  CHECK(defs.get(HotkeyAction::ToggleVisibility) == "Ctrl+Alt+F9");
  CHECK(defs.get(HotkeyAction::CycleActivity) == "Ctrl+Alt+F10");
  CHECK(defs.get(HotkeyAction::ExitApp) == "Ctrl+Alt+F11");
  CHECK(defs.get(HotkeyAction::ToggleWidgetPeek) == "Ctrl+Alt+F8");

  CHECK(parseActionId("toggleTier") == HotkeyAction::ToggleTier);
  CHECK(parseActionId("toggleVisibility") == HotkeyAction::ToggleVisibility);
  CHECK(parseActionId("cycleActivity") == HotkeyAction::CycleActivity);
  CHECK(parseActionId("exitApp") == HotkeyAction::ExitApp);
  CHECK(!parseActionId("unknownAction").has_value());

  CHECK(actionFromWin32Id(1) == HotkeyAction::ToggleTier);
  CHECK(actionFromWin32Id(3) == HotkeyAction::ToggleVisibility);
  CHECK(actionFromWin32Id(4) == HotkeyAction::CycleActivity);
  CHECK(actionFromWin32Id(5) == HotkeyAction::ExitApp);
  CHECK(!actionFromWin32Id(2).has_value());
  CHECK(!actionFromWin32Id(99).has_value());

  const auto v = validateBindings(defs);
  CHECK(v.ok);
  CHECK(v.canonicalConfig == defs);
}

void testParseAndCanonicalNormalization() {
  {
    auto p = parseHotkey("  alt + ctrl + space  ");
    CHECK(p.valid);
    CHECK(!p.disabled);
    CHECK(p.modifiers == (kModControl | kModAlt));
    CHECK(p.vk == 0x20u);
    CHECK(p.canonical == "Ctrl+Alt+Space");
  }
  {
    auto p = parseHotkey("win+shift+i");
    CHECK(p.valid);
    CHECK(!p.disabled);
    CHECK(p.modifiers == (kModShift | kModWin));
    CHECK(p.vk == static_cast<uint32_t>('I'));
    CHECK(p.canonical == "Shift+Win+I");
  }
  {
    auto p = parseHotkey("CONTROL+SUPER+f24");
    CHECK(p.valid);
    CHECK(!p.disabled);
    CHECK(p.modifiers == (kModControl | kModWin));
    CHECK(p.vk == 0x87u);
    CHECK(p.canonical == "Ctrl+Win+F24");
  }
  {
    auto p = parseHotkey("meta + alt + pgup");
    CHECK(p.valid);
    CHECK(p.canonical == "Alt+Win+PageUp");
    CHECK(p.vk == 0x21u);
  }
  {
    auto p = parseHotkey("");
    CHECK(p.valid);
    CHECK(p.disabled);
    CHECK(p.canonical.empty());
    CHECK(p.modifiers == 0);
    CHECK(p.vk == 0);
  }
  {
    auto p = parseHotkey("   \t  ");
    CHECK(p.valid);
    CHECK(p.disabled);
    CHECK(p.canonical.empty());
  }
}

void testInvalidAndMaliciousInputs() {
  const std::vector<std::pair<std::string, std::string>> badCases = {
      {"F7", "MISSING_MODIFIER"},
      {"A", "MISSING_MODIFIER"},
      {"Ctrl+Alt", "MISSING_PRIMARY_KEY"},
      {"Ctrl+Ctrl+A", "DUPLICATE_MODIFIER"},
      {"Win+Super+I", "DUPLICATE_MODIFIER"},
      {"Ctrl+A+B", "MULTIPLE_PRIMARY_KEYS"},
      {"Ctrl++A", "EMPTY_TOKEN"},
      {"+Ctrl+A", "EMPTY_TOKEN"},
      {"Ctrl+A+", "EMPTY_TOKEN"},
      {"Ctrl+F0", "UNKNOWN_KEY"},
      {"Ctrl+F01", "UNKNOWN_KEY"},
      {"Ctrl+F25", "UNKNOWN_KEY"},
      {"Ctrl+NotAKey", "UNKNOWN_KEY"},
      {"Ctrl+A\n", "INVALID_CHARACTER"},
      {std::string("Ctrl+A\x01", 7), "INVALID_CHARACTER"},
      {"Ctrl+\xE4\xB8\xAD", "INVALID_CHARACTER"},
      {std::string(80, 'A'), "HOTKEY_TOO_LONG"},
  };

  for (const auto& [raw, expectedErr] : badCases) {
    auto p = parseHotkey(raw);
    CHECK(!p.valid);
    CHECK(p.errorCode == expectedErr);
  }
}

void testReservedShortcutsRejected() {
  const std::vector<std::string> reserved = {
      "Ctrl+Alt+Delete",
      "alt+control+del",
      "Ctrl+Shift+Escape",
      "Ctrl+Esc",
      "Alt+Tab",
      "Alt+Shift+Tab",
      "Alt+F4",
      "Win+L",
      "Win+D",
      "Win+E",
      "Win+R",
      "Win+Tab",
      "Win+Space",
      "Windows+PrintScreen",
  };
  for (const auto& raw : reserved) {
    auto p = parseHotkey(raw);
    CHECK(!p.valid);
    CHECK(p.errorCode == "RESERVED_SHORTCUT");
  }
}

void testConflictDetection() {
  // Internal duplicate even with shuffled modifiers & different casing
  auto cfg = HotkeyConfigMap::defaults();
  cfg.set(HotkeyAction::ToggleTier, "alt+ctrl+k");
  cfg.set(HotkeyAction::CycleActivity, "CTRL+ALT+K");
  auto v = validateBindings(cfg);
  CHECK(!v.ok);
  CHECK(v.errorCode == "DUPLICATE_HOTKEY");
  CHECK(v.actionId == "cycleActivity");
  CHECK(v.conflictActionId == "toggleTier");

  // Disabled bindings (empty string) must NOT conflict with each other
  auto allDisabled = HotkeyConfigMap::defaults();
  allDisabled.set(HotkeyAction::ToggleTier, "");
  allDisabled.set(HotkeyAction::ToggleVisibility, "   ");
  allDisabled.set(HotkeyAction::CycleActivity, "");
  allDisabled.set(HotkeyAction::ExitApp, "");
  allDisabled.set(HotkeyAction::ToggleWidgetPeek, "");
  auto vDisabled = validateBindings(allDisabled);
  CHECK(vDisabled.ok);
  for (const auto& b : vDisabled.canonicalConfig.bindings) {
    CHECK(b.empty());
  }

  // Conflict against external QuickReminderHotkey
  auto cfgExt = HotkeyConfigMap::defaults();
  cfgExt.set(HotkeyAction::ToggleVisibility, "Shift+Ctrl+R");
  auto vExt = validateBindings(cfgExt, "ctrl+shift+r");
  CHECK(!vExt.ok);
  CHECK(vExt.errorCode == "CONFLICTS_WITH_QUICK_HOTKEY");
  CHECK(vExt.actionId == "toggleVisibility");
  CHECK(vExt.conflictActionId == "QuickReminderHotkey");
}

void testJsonRoundTripAndValidation() {
  auto cfg = HotkeyConfigMap::defaults();
  cfg.set(HotkeyAction::ToggleTier, "Ctrl+Alt+Space");
  cfg.set(HotkeyAction::ExitApp, "");

  const std::string json = serializeHotkeyConfigJson(cfg);
  HotkeyConfigMap parsed;
  std::string errCode, errZh;
  CHECK(parseHotkeyConfigJson(json, parsed, &errCode, &errZh));
  CHECK(parsed == cfg);

  // Unknown action rejected in strict mode
  CHECK(!parseHotkeyConfigJson(R"({"unknownKey":"Ctrl+Alt+K"})", parsed, &errCode, &errZh, true));
  CHECK(errCode == "UNKNOWN_ACTION");

  // Non-string type rejected
  CHECK(!parseHotkeyConfigJson(R"({"toggleTier":123})", parsed, &errCode, &errZh, true));
  CHECK(errCode == "INVALID_FIELD_TYPE");

  // Malformed JSON rejected
  CHECK(!parseHotkeyConfigJson("{bad json", parsed, &errCode, &errZh, true));
  CHECK(errCode == "INVALID_JSON");

  // Reserved shortcut inside JSON rejected
  CHECK(!parseHotkeyConfigJson(R"({"exitApp":"Alt+F4"})", parsed, &errCode, &errZh, true));
  CHECK(errCode == "RESERVED_SHORTCUT");
}

void testRuntimeManagerRebindDisableAndRollback() {
  struct FakeOs {
    std::map<std::pair<uint32_t, uint32_t>, int> keyToId;
    std::map<int, std::pair<uint32_t, uint32_t>> idToKey;
    std::pair<uint32_t, uint32_t> occupiedByOtherApp{0, 0};
    std::pair<uint32_t, uint32_t> failRestoreCombo{0, 0};

    bool reg(int id, uint32_t mods, uint32_t vk, uint32_t& outErr) {
      const uint32_t cleanMods = mods & ~kModNoRepeat;
      const auto combo = std::make_pair(cleanMods, vk);
      if (combo == occupiedByOtherApp || combo == failRestoreCombo) {
        outErr = kSysErrHotkeyAlreadyRegistered;
        return false;
      }
      if (keyToId.contains(combo) || idToKey.contains(id)) {
        outErr = kSysErrHotkeyAlreadyRegistered;
        return false;
      }
      keyToId[combo] = id;
      idToKey[id] = combo;
      outErr = 0;
      return true;
    }

    bool unreg(int id) {
      auto it = idToKey.find(id);
      if (it == idToKey.end()) return false;
      keyToId.erase(it->second);
      idToKey.erase(it);
      return true;
    }
  } os;

  HotkeyRuntimeManager mgr(
      [&](int id, uint32_t mods, uint32_t vk, uint32_t& err) {
        return os.reg(id, mods, vk, err);
      },
      [&](int id) { return os.unreg(id); });

  // 1. Startup with one key occupied by another app (rollbackOnFailure=false):
  //    must register the other 4 (including ToggleWidgetPeek default Ctrl+Alt+F8) and honestly report conflict with err=1409.
  os.occupiedByOtherApp = {kModControl | kModAlt, 0x76u};  // Ctrl+Alt+F7
  auto rep1 = mgr.applyConfig(HotkeyConfigMap::defaults(), "", false);
  CHECK(!rep1.allSucceeded);
  CHECK(rep1.registeredCount == 4);
  CHECK(rep1.failedCount == 1);
  CHECK(rep1.disabledCount == kActionCount - 5);
  CHECK(rep1.errorCode == "OS_HOTKEY_CONFLICT");
  CHECK(rep1.conflictHotkeyId == "toggleTier");
  CHECK(rep1.entries[0].status == RegistrationStatus::Conflict);
  CHECK(rep1.entries[0].systemError == kSysErrHotkeyAlreadyRegistered);
  CHECK(!rep1.entries[0].suggestedHotkey.empty());
  CHECK(rep1.entries[0].suggestedHotkey != "Ctrl+Alt+F7");
  CHECK(rep1.suggestedHotkey == rep1.entries[0].suggestedHotkey);
  CHECK(!mgr.isRegistered(HotkeyAction::ToggleTier));
  CHECK(mgr.isRegistered(HotkeyAction::ToggleVisibility));

  // Verify report JSON contains structured conflict info
  const std::string repJson = serializeRegistrationReportJson(rep1);
  CHECK(repJson.find("\"allSucceeded\":false") != std::string::npos);
  CHECK(repJson.find("\"systemError\":1409") != std::string::npos);
  CHECK(repJson.find("\"status\":\"conflict\"") != std::string::npos);
  CHECK(repJson.find("\"suggestedHotkey\":\"") != std::string::npos);

  // 2. Dynamic rebind: move ToggleTier to Ctrl+Alt+Space and disable ExitApp
  auto cfg2 = HotkeyConfigMap::defaults();
  cfg2.set(HotkeyAction::ToggleTier, "alt+ctrl+space");
  cfg2.set(HotkeyAction::ExitApp, "");
  auto rep2 = mgr.applyConfig(cfg2, "", true);
  CHECK(rep2.allSucceeded);
  CHECK(rep2.registeredCount == 4);
  CHECK(rep2.disabledCount == kActionCount - 4);
  CHECK(rep2.failedCount == 0);
  CHECK(mgr.isRegistered(HotkeyAction::ToggleTier));
  CHECK(!mgr.isRegistered(HotkeyAction::ExitApp));
  CHECK(mgr.activeConfig().get(HotkeyAction::ToggleTier) == "Ctrl+Alt+Space");

  // 3. Swap two active hotkeys (ToggleVisibility <-> CycleActivity): must succeed without self-conflict
  auto cfgSwap = mgr.activeConfig();
  cfgSwap.set(HotkeyAction::ToggleVisibility, "Ctrl+Alt+F10");
  cfgSwap.set(HotkeyAction::CycleActivity, "Ctrl+Alt+F9");
  auto repSwap = mgr.applyConfig(cfgSwap, "", true);
  CHECK(repSwap.allSucceeded);
  CHECK(repSwap.registeredCount == 4);

  // 4. Update with OS conflict + rollbackOnFailure=true:
  //    must fail AND atomically restore previous registrations!
  auto cfgBadOs = mgr.activeConfig();
  cfgBadOs.set(HotkeyAction::CycleActivity, "Ctrl+Alt+F7");  // occupied by other app
  auto repRollback = mgr.applyConfig(cfgBadOs, "", true);
  CHECK(!repRollback.allSucceeded);
  CHECK(repRollback.errorCode == "OS_HOTKEY_CONFLICT");
  CHECK(repRollback.conflictHotkeyId == "cycleActivity");
  // Previous config & OS registrations must remain intact
  CHECK(mgr.activeConfig() == cfgSwap);
  CHECK(mgr.isRegistered(HotkeyAction::ToggleTier));
  CHECK(mgr.isRegistered(HotkeyAction::ToggleVisibility));
  CHECK(mgr.isRegistered(HotkeyAction::CycleActivity));
  CHECK(os.idToKey.size() == 4);

  // 5. Rollback restore failure must not claim the old hotkey is still registered.
  os.occupiedByOtherApp = {0, 0};
  auto cfgReady = HotkeyConfigMap::defaults();
  auto repReady = mgr.applyConfig(cfgReady, "", true);
  CHECK(repReady.allSucceeded);
  CHECK(mgr.isRegistered(HotkeyAction::ToggleTier));
  os.occupiedByOtherApp = {kModControl | kModAlt, 0x20u};  // Ctrl+Alt+Space occupied
  os.failRestoreCombo = {kModControl | kModAlt, 0x76u};    // Ctrl+Alt+F7 restore fails
  auto cfgRestoreFail = mgr.activeConfig();
  cfgRestoreFail.set(HotkeyAction::ToggleTier, "Ctrl+Alt+Space");
  auto repRestoreFail = mgr.applyConfig(cfgRestoreFail, "", true);
  CHECK(!repRestoreFail.allSucceeded);
  CHECK(!mgr.isRegistered(HotkeyAction::ToggleTier));
  CHECK(mgr.report().errorCode == "HOTKEY_ROLLBACK_RESTORE_FAILED");
  CHECK(mgr.report().entries[0].status == RegistrationStatus::Conflict ||
        mgr.report().entries[0].status == RegistrationStatus::Failed);
  CHECK(mgr.report().failedCount >= 1);

  // 6. Unregister all cleanly
  os.failRestoreCombo = {0, 0};
  os.occupiedByOtherApp = {0, 0};
  mgr.unregisterAll();
  CHECK(os.idToKey.empty());
  CHECK(mgr.report().registeredCount == 0);
  CHECK(mgr.report().disabledCount == kActionCount);
}

void testWorkflowExtensionsAndSuggestion() {
  const auto defs = HotkeyConfigMap::defaults();
  // 6 workflow hotkeys are default-disabled; ToggleWidgetPeek defaults to Ctrl+Alt+F8.
  CHECK(defs.get(HotkeyAction::OpenClipboard).empty());
  CHECK(defs.get(HotkeyAction::OpenFileShelf).empty());
  CHECK(defs.get(HotkeyAction::ApproveAiSession).empty());
  CHECK(defs.get(HotkeyAction::RejectAiSession).empty());
  CHECK(defs.get(HotkeyAction::ToggleFocusTimer).empty());
  CHECK(defs.get(HotkeyAction::JoinActiveMeeting).empty());
  CHECK(defs.get(HotkeyAction::ToggleWidgetPeek) == "Ctrl+Alt+F8");

  CHECK(parseActionId("openClipboard") == HotkeyAction::OpenClipboard);
  CHECK(parseActionId("openFileShelf") == HotkeyAction::OpenFileShelf);
  CHECK(parseActionId("approveAiSession") == HotkeyAction::ApproveAiSession);
  CHECK(parseActionId("rejectAiSession") == HotkeyAction::RejectAiSession);
  CHECK(parseActionId("toggleFocusTimer") == HotkeyAction::ToggleFocusTimer);
  CHECK(parseActionId("joinActiveMeeting") == HotkeyAction::JoinActiveMeeting);
  CHECK(parseActionId("toggleWidgetPeek") == HotkeyAction::ToggleWidgetPeek);

  CHECK(actionFromWin32Id(10) == HotkeyAction::OpenClipboard);
  CHECK(actionFromWin32Id(11) == HotkeyAction::OpenFileShelf);
  CHECK(actionFromWin32Id(12) == HotkeyAction::ApproveAiSession);
  CHECK(actionFromWin32Id(13) == HotkeyAction::RejectAiSession);
  CHECK(actionFromWin32Id(14) == HotkeyAction::ToggleFocusTimer);
  CHECK(actionFromWin32Id(15) == HotkeyAction::JoinActiveMeeting);
  CHECK(actionFromWin32Id(16) == HotkeyAction::ToggleWidgetPeek);

  // Legacy 4-key JSON still parses cleanly with workflow actions defaulting cleanly (ToggleWidgetPeek -> Ctrl+Alt+F8).
  HotkeyConfigMap legacyParsed;
  std::string errCode, errZh;
  CHECK(parseHotkeyConfigJson(
      R"({"toggleTier":"Ctrl+Alt+F7","toggleVisibility":"Ctrl+Alt+F9","cycleActivity":"Ctrl+Alt+F10","exitApp":"Ctrl+Alt+F11"})",
      legacyParsed, &errCode, &errZh, true));
  CHECK(legacyParsed.get(HotkeyAction::OpenClipboard).empty());
  CHECK(legacyParsed.get(HotkeyAction::JoinActiveMeeting).empty());
  CHECK(legacyParsed.get(HotkeyAction::ToggleWidgetPeek) == "Ctrl+Alt+F8");

  // Alternative hotkey suggestion avoids current conflict, already-bound keys, and reserved keys.
  const auto pV = parseHotkey("Ctrl+Alt+V");
  const auto pShiftV = parseHotkey("Ctrl+Shift+V");
  const std::vector<std::pair<uint32_t, uint32_t>> occupied = {
      {pV.modifiers, pV.vk},
      {pShiftV.modifiers, pShiftV.vk},
  };
  const auto alt = suggestAlternativeHotkey(pV.modifiers, pV.vk, occupied);
  CHECK(!alt.empty());
  CHECK(alt != "Ctrl+Alt+V");
  CHECK(alt != "Ctrl+Shift+V");
  const auto altParsed = parseHotkey(alt);
  CHECK(altParsed.valid && !altParsed.disabled);
}

}  // namespace

int main() {
  testDefaultsAndMetadata();
  testParseAndCanonicalNormalization();
  testInvalidAndMaliciousInputs();
  testReservedShortcutsRejected();
  testConflictDetection();
  testJsonRoundTripAndValidation();
  testRuntimeManagerRebindDisableAndRollback();
  testWorkflowExtensionsAndSuggestion();

  if (g_failures > 0) {
    std::fprintf(stderr, "hotkey_engine_test FAILED (%d failures)\n", g_failures);
    return 1;
  }
  std::printf("hotkey_engine_test PASSED (all 8 suites)\n");
  return 0;
}
