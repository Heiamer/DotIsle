#include "usb_system_core.h"

#include <cstdio>
#include <cstdlib>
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

using namespace island::usb_system;

void testDriveLetterNormalization() {
  char letter = 0;
  DriveValidationError err = DriveValidationError::Ok;
  std::string msg;

  CHECK(normalizeDriveLetter("e", letter, err, &msg) && letter == 'E' && err == DriveValidationError::Ok);
  CHECK(normalizeDriveLetter("E", letter, err, &msg) && letter == 'E');
  CHECK(normalizeDriveLetter("e:", letter, err, &msg) && letter == 'E');
  CHECK(normalizeDriveLetter("E:\\", letter, err, &msg) && letter == 'E');
  CHECK(normalizeDriveLetter("f:/", letter, err, &msg) && letter == 'F');
  CHECK(normalizeDriveLetter("  g:\\  ", letter, err, &msg) && letter == 'G');
  CHECK(canonicalDriveRoot('e') == "E:\\");
  CHECK(canonicalVolumeDevicePath('e') == "\\\\.\\E:");

  const std::vector<std::pair<std::string, DriveValidationError>> badInputs = {
      {"", DriveValidationError::EmptyInput},
      {"   \t ", DriveValidationError::EmptyInput},
      {"..", DriveValidationError::PathTraversal},
      {"E:\\..", DriveValidationError::PathTraversal},
      {"\\\\server\\share", DriveValidationError::UncOrDevicePath},
      {"//server/share", DriveValidationError::UncOrDevicePath},
      {"\\\\.\\C:", DriveValidationError::UncOrDevicePath},
      {"\\\\?\\E:", DriveValidationError::UncOrDevicePath},
      {"\\??\\E:", DriveValidationError::UncOrDevicePath},
      {"E:\\folder", DriveValidationError::InvalidFormat},
      {"E:\\file.txt", DriveValidationError::InvalidFormat},
      {"1:", DriveValidationError::InvalidFormat},
      {"EE:", DriveValidationError::InvalidFormat},
      {"E;", DriveValidationError::InvalidFormat},
      {"E:x", DriveValidationError::InvalidFormat},
      {"E:\n", DriveValidationError::InvalidFormat},
      {"\xE4\xB8\xAD:", DriveValidationError::InvalidFormat},
  };
  for (const auto& [raw, expectedErr] : badInputs) {
    CHECK(!normalizeDriveLetter(raw, letter, err, &msg));
    CHECK(err == expectedErr);
  }
}

void testSystemDriveProtectionAndUsbDispatcher() {
  int ejectCalls = 0;
  int openCalls = 0;
  char lastEjected = 0;

  std::vector<RemovableDriveInfo> mockDrives = {
      {'C', "C:\\", "System", "DISK\\0", "fixed", 500000000000ULL, 100000000000ULL, true, false, false, false, true},
      {'D', "D:\\", "Data", "DISK\\1", "fixed", 1000000000000ULL, 200000000000ULL, false, false, false, false, false},
      {'E', "E:\\", "USB_WORK", "USBSTOR\\1", "usb", 64000000000ULL, 32000000000ULL, true, false, false, false, true},
      {'F', "F:\\", "USB_BUSY", "USBSTOR\\2", "usb", 32000000000ULL, 16000000000ULL, true, false, false, false, true},
  };

  UsbBackendAdapter adapter{};
  adapter.getSystemContext = []() {
    SystemDriveContext ctx{};
    ctx.systemDrive = 'C';
    ctx.windowsDrive = 'W';
    ctx.bootDrive = 'B';
    ctx.appDrive = 'A';
    return ctx;
  };
  adapter.enumerateDrives = [&]() { return mockDrives; };
  adapter.ejectDrive = [&](char letter) {
    ++ejectCalls;
    lastEjected = letter;
    UsbActionResult r{};
    r.driveRoot = canonicalDriveRoot(letter);
    if (letter == 'F') {
      r.ok = false;
      r.method = "cm_eject";
      r.errorCode = "EJECT_VETOED";
      r.systemError = 23u;  // CR_REMOVE_VETOED
      r.vetoType = 6u;      // PNP_VetoOutstandingOpen
      r.vetoName = "notepad.exe";
      r.messageZh = "安全弹出被系统拒绝";
      return r;
    }
    r.ok = true;
    r.method = "cm_eject";
    r.messageZh = "已安全弹出 " + r.driveRoot;
    return r;
  };
  adapter.openInExplorer = [&](char letter) {
    ++openCalls;
    UsbActionResult r{};
    r.ok = true;
    r.driveRoot = canonicalDriveRoot(letter);
    r.method = "explorer";
    r.messageZh = "已打开 " + r.driveRoot;
    return r;
  };

  UsbActionDispatcher dispatcher(std::move(adapter));

  // Listing must force C: to non-ejectable even if backend reported isRemovable=true!
  const auto listed = dispatcher.listRemovableDrives();
  CHECK(listed.size() == 4);
  CHECK(listed[0].driveLetter == 'C' && listed[0].isSystemDrive && !listed[0].ejectable);
  CHECK(listed[1].driveLetter == 'D' && !listed[1].ejectable);
  CHECK(listed[2].driveLetter == 'E' && listed[2].ejectable);

  // Hard protection against C:, W: (windowsDrive), B: (bootDrive), A: (appDrive)
  for (const char* protectedDrive : {"C:", "c:\\", "C", "W:", "B:", "A:"}) {
    auto r = dispatcher.eject(protectedDrive);
    CHECK(!r.ok);
    CHECK(r.errorCode == "SYSTEM_DRIVE_PROTECTED");
  }
  CHECK(ejectCalls == 0);

  // Non-removable fixed disk D: must be rejected before calling backend
  {
    auto r = dispatcher.eject("D:");
    CHECK(!r.ok);
    CHECK(r.errorCode == "DRIVE_NOT_REMOVABLE");
    CHECK(ejectCalls == 0);
  }

  // Non-existent drive Z: must be rejected before calling backend
  {
    auto r = dispatcher.eject("Z:");
    CHECK(!r.ok);
    CHECK(r.errorCode == "DRIVE_NOT_FOUND");
    CHECK(ejectCalls == 0);
  }

  // Malicious path must be rejected before calling backend
  {
    auto r = dispatcher.eject("\\\\.\\E:");
    CHECK(!r.ok);
    CHECK(r.errorCode == "UNC_OR_DEVICE_PATH_REJECTED");
    CHECK(ejectCalls == 0);
  }

  // Valid removable USB E: succeeds
  {
    auto r = dispatcher.eject("e:/");
    CHECK(r.ok);
    CHECK(r.driveRoot == "E:\\");
    CHECK(r.method == "cm_eject");
    CHECK(lastEjected == 'E');
    CHECK(ejectCalls == 1);
  }

  // Vetoed removable USB F: honestly reports failure + veto details
  {
    auto r = dispatcher.eject("F:");
    CHECK(!r.ok);
    CHECK(r.errorCode == "EJECT_VETOED");
    CHECK(r.vetoType == 6u);
    CHECK(r.vetoName == "notepad.exe");
    CHECK(ejectCalls == 2);
    const std::string json = island::backup::serializeCanonicalJson(usbActionResultToJsonValue(r));
    CHECK(json.find("\"success\":false") != std::string::npos);
    CHECK(json.find("\"vetoName\":\"notepad.exe\"") != std::string::npos);
  }

  // Open valid removable drive vs missing drive
  {
    auto rOk = dispatcher.openDrive("e:");
    CHECK(rOk.ok);
    CHECK(rOk.method == "explorer");
    CHECK(openCalls == 1);

    auto rMiss = dispatcher.openDrive("Z:");
    CHECK(!rMiss.ok);
    CHECK(rMiss.errorCode == "DRIVE_NOT_FOUND");
    CHECK(openCalls == 1);
  }
}

void testNightLightBlobCodec() {
  // Valid 41-byte OFF blob (header 0x02, byte[18] == 0x13)
  std::vector<uint8_t> offBlob(41, 0x00u);
  offBlob[0] = 0x02u;
  offBlob[10] = 0x05u;
  offBlob[18] = 0x13u;

  auto stOff = parseNightLightStateBlob(offBlob);
  CHECK(stOff.has_value() && !(*stOff));

  // Toggle OFF -> ON (41 -> 43 bytes, byte[18] == 0x15, seq incremented)
  std::vector<uint8_t> onBlob;
  CHECK(buildToggledNightLightBlob(offBlob, true, onBlob));
  CHECK(onBlob.size() == 43);
  CHECK(onBlob[18] == 0x15u);
  CHECK(onBlob[23] == 0x10u && onBlob[24] == 0x00u);
  CHECK(onBlob[10] == 0x06u);

  auto stOn = parseNightLightStateBlob(onBlob);
  CHECK(stOn.has_value() && *stOn);

  // Idempotent enable
  std::vector<uint8_t> onAgain;
  CHECK(buildToggledNightLightBlob(onBlob, true, onAgain));
  CHECK(onAgain == onBlob);

  // Toggle ON -> OFF (43 -> 41 bytes, byte[18] == 0x13)
  std::vector<uint8_t> backOff;
  CHECK(buildToggledNightLightBlob(onBlob, false, backOff));
  CHECK(backOff.size() == 41);
  CHECK(backOff[18] == 0x13u);
  auto stBackOff = parseNightLightStateBlob(backOff);
  CHECK(stBackOff.has_value() && !(*stBackOff));

  // Truncated / malformed / oversized blobs safely rejected
  std::vector<uint8_t> tooShort(10, 0x02u);
  CHECK(!parseNightLightStateBlob(tooShort).has_value());
  std::vector<uint8_t> badMarker(41, 0x00u);
  badMarker[0] = 0x02u;
  badMarker[18] = 0x99u;
  CHECK(!parseNightLightStateBlob(badMarker).has_value());
  std::vector<uint8_t> dummy;
  CHECK(!buildToggledNightLightBlob(badMarker, true, dummy));
  std::vector<uint8_t> oversized(5000, 0x02u);
  oversized[18] = 0x15u;
  CHECK(!parseNightLightStateBlob(oversized).has_value());
}

void testSystemToggleDispatcher() {
  CHECK(parseSystemToggleTarget("bluetooth") == SystemToggleKind::Bluetooth);
  CHECK(parseSystemToggleTarget("BT") == SystemToggleKind::Bluetooth);
  CHECK(parseSystemToggleTarget("wi-fi") == SystemToggleKind::Wifi);
  CHECK(parseSystemToggleTarget("night_light") == SystemToggleKind::NightLight);
  CHECK(parseSystemToggleTarget("MicMute") == SystemToggleKind::MicMute);
  CHECK(!parseSystemToggleTarget("brightness").has_value());
  CHECK(!parseSystemToggleTarget("perAppVolume").has_value());

  CHECK(parseToggleMode("") == ToggleMode::Toggle);
  CHECK(parseToggleMode("toggle") == ToggleMode::Toggle);
  CHECK(parseToggleMode("on") == ToggleMode::Enable);
  CHECK(parseToggleMode("disable") == ToggleMode::Disable);
  CHECK(parseToggleMode("query") == ToggleMode::Query);
  CHECK(!parseToggleMode("explode").has_value());

  bool btState = false;
  bool micState = true;
  bool simulateLyingBackend = false;

  SystemToggleBackendAdapter adapter{};
  adapter.queryStatus = [&](SystemToggleKind kind) {
    SystemToggleStatus st{};
    st.kind = kind;
    switch (kind) {
      case SystemToggleKind::Bluetooth:
        st.supported = true;
        st.available = true;
        st.enabled = btState;
        break;
      case SystemToggleKind::Wifi:
        st.supported = false;
        st.available = false;
        st.errorCode = "HARDWARE_UNAVAILABLE";
        st.messageZh = "无 Wi-Fi 适配器";
        break;
      case SystemToggleKind::NightLight:
        st.supported = true;
        st.available = false;
        st.errorCode = "NIGHT_LIGHT_UNAVAILABLE";
        st.messageZh = "夜间模式不可用";
        break;
      case SystemToggleKind::MicMute:
        st.supported = true;
        st.available = true;
        st.enabled = micState;
        break;
      case SystemToggleKind::Count:
        break;
    }
    return st;
  };
  adapter.setEnabled = [&](SystemToggleKind kind, bool desired) {
    SystemToggleResult r{};
    r.target = std::string(toggleKindId(kind));
    if (kind == SystemToggleKind::Bluetooth) {
      if (simulateLyingBackend) {
        // Backend falsely claims ok=true while returning opposite state
        r.ok = true;
        r.currentEnabled = !desired;
        return r;
      }
      btState = desired;
      r.ok = true;
      r.currentEnabled = btState;
      return r;
    }
    if (kind == SystemToggleKind::MicMute) {
      r.ok = false;
      r.errorCode = "PERMISSION_DENIED";
      r.systemError = 5u;
      r.currentEnabled = micState;
      r.messageZh = "权限不足";
      return r;
    }
    r.ok = false;
    r.errorCode = "UNSUPPORTED_FEATURE";
    return r;
  };

  SystemToggleDispatcher dispatcher(std::move(adapter));

  // Query all 4
  const auto all = dispatcher.queryAll();
  CHECK(all[static_cast<std::size_t>(SystemToggleKind::Bluetooth)].state == "off");
  CHECK(all[static_cast<std::size_t>(SystemToggleKind::Wifi)].state == "unsupported");
  CHECK(all[static_cast<std::size_t>(SystemToggleKind::NightLight)].state == "unavailable");
  CHECK(all[static_cast<std::size_t>(SystemToggleKind::MicMute)].state == "on");

  // Unknown target / action rejected
  {
    auto r = dispatcher.execute("brightness", "toggle");
    CHECK(!r.ok && r.errorCode == "INVALID_TARGET");
    auto r2 = dispatcher.execute("bluetooth", "invalidAction");
    CHECK(!r2.ok && r2.errorCode == "INVALID_ACTION");
  }

  // Unsupported Wi-Fi and unavailable Night Light must NEVER return ok=true
  {
    auto rWifi = dispatcher.execute("wifi", "toggle");
    CHECK(!rWifi.ok && rWifi.errorCode == "HARDWARE_UNAVAILABLE");
    auto rNl = dispatcher.execute("nightLight", "enable");
    CHECK(!rNl.ok && rNl.errorCode == "NIGHT_LIGHT_UNAVAILABLE");
  }

  // Bluetooth toggle OFF -> ON -> OFF
  {
    auto r1 = dispatcher.execute("bluetooth", "toggle");
    CHECK(r1.ok);
    CHECK(r1.previousEnabled.has_value() && !(*r1.previousEnabled));
    CHECK(r1.currentEnabled.has_value() && *r1.currentEnabled);
    CHECK(r1.state == "on");

    auto r2 = dispatcher.execute("bluetooth", "disable");
    CHECK(r2.ok);
    CHECK(r2.previousEnabled.has_value() && *r2.previousEnabled);
    CHECK(r2.currentEnabled.has_value() && !(*r2.currentEnabled));
    CHECK(r2.state == "off");
  }

  // MicMute backend failure must propagate real error code
  {
    auto rMic = dispatcher.execute("micMute", "toggle");
    CHECK(!rMic.ok);
    CHECK(rMic.errorCode == "PERMISSION_DENIED");
    CHECK(rMic.systemError == 5u);
    CHECK(rMic.currentEnabled.has_value() && *rMic.currentEnabled);
  }

  // Anti-lying post-condition guard catches contradictory backend
  {
    simulateLyingBackend = true;
    auto rLie = dispatcher.execute("bluetooth", "enable");
    CHECK(!rLie.ok);
    CHECK(rLie.errorCode == "STATE_VERIFICATION_FAILED");
    simulateLyingBackend = false;
  }

  // Verify JSON serialization
  const std::string stJson =
      island::backup::serializeCanonicalJson(toggleStatusToJsonValue(all[0]));
  CHECK(stJson.find("\"target\":\"bluetooth\"") != std::string::npos);
}

}  // namespace

int main() {
  testDriveLetterNormalization();
  testSystemDriveProtectionAndUsbDispatcher();
  testNightLightBlobCodec();
  testSystemToggleDispatcher();

  if (g_failures > 0) {
    std::fprintf(stderr, "usb_system_core_test FAILED (%d failures)\n", g_failures);
    return 1;
  }
  std::printf("usb_system_core_test PASSED (all 4 suites)\n");
  return 0;
}
