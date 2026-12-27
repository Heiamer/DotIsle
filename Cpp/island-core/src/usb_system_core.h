#pragma once

#include "config_backup.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace island::usb_system {

// ============================================================================
// Part 1: Removable USB Drive Model, Normalization & Safety Guard
// ============================================================================

enum class DriveValidationError : uint8_t {
  Ok = 0,
  EmptyInput = 1,
  InvalidFormat = 2,
  PathTraversal = 3,
  UncOrDevicePath = 4,
  SystemDriveProtected = 5,
  NotRemovable = 6,
  DriveNotFound = 7,
};

inline std::string_view driveValidationCode(DriveValidationError err) noexcept {
  switch (err) {
    case DriveValidationError::Ok: return "OK";
    case DriveValidationError::EmptyInput: return "EMPTY_DRIVE";
    case DriveValidationError::InvalidFormat: return "INVALID_DRIVE_FORMAT";
    case DriveValidationError::PathTraversal: return "PATH_TRAVERSAL_REJECTED";
    case DriveValidationError::UncOrDevicePath: return "UNC_OR_DEVICE_PATH_REJECTED";
    case DriveValidationError::SystemDriveProtected: return "SYSTEM_DRIVE_PROTECTED";
    case DriveValidationError::NotRemovable: return "DRIVE_NOT_REMOVABLE";
    case DriveValidationError::DriveNotFound: return "DRIVE_NOT_FOUND";
  }
  return "INVALID_DRIVE_FORMAT";
}

struct RemovableDriveInfo {
  char driveLetter = 0;          // 'A'..'Z'
  std::string rootPath;          // e.g. "E:\\"
  std::string volumeLabel;
  std::string deviceInstanceId;
  std::string busType;           // "usb" | "sd" | "removable" | "fixed" | "unknown"
  uint64_t totalBytes = 0;
  uint64_t freeBytes = 0;
  bool isRemovable = false;
  bool isSystemDrive = false;
  bool isWindowsDrive = false;
  bool isBootDrive = false;
  bool ejectable = false;
};

struct SystemDriveContext {
  char systemDrive = 'C';
  char windowsDrive = 'C';
  char bootDrive = 'C';
  char appDrive = 0;
};

inline char toUpperAsciiChar(char c) noexcept {
  if (c >= 'a' && c <= 'z') return static_cast<char>(c - ('a' - 'A'));
  return c;
}

inline std::string canonicalDriveRoot(char letter) {
  const char up = toUpperAsciiChar(letter);
  std::string s;
  s.push_back(up);
  s.push_back(':');
  s.push_back('\\');
  return s;
}

inline std::string canonicalVolumeDevicePath(char letter) {
  const char up = toUpperAsciiChar(letter);
  std::string s = "\\\\.\\";
  s.push_back(up);
  s.push_back(':');
  return s;
}

inline std::wstring canonicalDriveRootWide(char letter) {
  const wchar_t up = static_cast<wchar_t>(toUpperAsciiChar(letter));
  std::wstring s;
  s.push_back(up);
  s.push_back(L':');
  s.push_back(L'\\');
  return s;
}

// Strictly normalizes a drive input such as "E", "e:", "E:\\", "E:/" into 'E'.
// Rejects empty strings, control chars, UNC/device paths, traversal, and subpaths.
inline bool normalizeDriveLetter(std::string_view raw,
                                 char& outLetter,
                                 DriveValidationError& outErr,
                                 std::string* outMessageZh = nullptr) {
  outLetter = 0;
  for (unsigned char c : raw) {
    if ((c < 0x20u && c != '\t') || c >= 0x7Fu) {
      outErr = DriveValidationError::InvalidFormat;
      if (outMessageZh) *outMessageZh = "盘符包含非法控制字符或非 ASCII 字符";
      return false;
    }
  }

  while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t')) {
    raw.remove_prefix(1);
  }
  while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t')) {
    raw.remove_suffix(1);
  }

  if (raw.empty()) {
    outErr = DriveValidationError::EmptyInput;
    if (outMessageZh) *outMessageZh = "盘符不能为空";
    return false;
  }

  if (raw.find("..") != std::string_view::npos) {
    outErr = DriveValidationError::PathTraversal;
    if (outMessageZh) *outMessageZh = "禁止包含路径穿越序列";
    return false;
  }

  if (raw.starts_with("\\\\") || raw.starts_with("//") ||
      raw.starts_with("\\??\\")) {
    outErr = DriveValidationError::UncOrDevicePath;
    if (outMessageZh) *outMessageZh = "禁止直接传入 UNC 或底层设备路径";
    return false;
  }

  if (raw.size() > 3) {
    outErr = DriveValidationError::InvalidFormat;
    if (outMessageZh) *outMessageZh = "盘符格式无效，仅允许单个驱动器盘符（例如 E:）";
    return false;
  }

  const unsigned char first = static_cast<unsigned char>(raw[0]);
  if (!((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z'))) {
    outErr = DriveValidationError::InvalidFormat;
    if (outMessageZh) *outMessageZh = "盘符首字符必须为英文字母 A-Z";
    return false;
  }

  if (raw.size() == 2 && raw[1] != ':') {
    outErr = DriveValidationError::InvalidFormat;
    if (outMessageZh) *outMessageZh = "盘符格式无效，应为 X 或 X: 或 X:\\";
    return false;
  }
  if (raw.size() == 3 && !(raw[1] == ':' && (raw[2] == '\\' || raw[2] == '/'))) {
    outErr = DriveValidationError::InvalidFormat;
    if (outMessageZh) *outMessageZh = "盘符格式无效，禁止附带子路径";
    return false;
  }

  outLetter = toUpperAsciiChar(raw[0]);
  outErr = DriveValidationError::Ok;
  return true;
}

inline bool isProtectedSystemDrive(char driveLetter,
                                   const SystemDriveContext& ctx) noexcept {
  const char up = toUpperAsciiChar(driveLetter);
  // Hard invariant: C: is ALWAYS protected regardless of runtime context.
  if (up == 'C') return true;
  if (ctx.systemDrive != 0 && up == toUpperAsciiChar(ctx.systemDrive)) return true;
  if (ctx.windowsDrive != 0 && up == toUpperAsciiChar(ctx.windowsDrive)) return true;
  if (ctx.bootDrive != 0 && up == toUpperAsciiChar(ctx.bootDrive)) return true;
  if (ctx.appDrive != 0 && up == toUpperAsciiChar(ctx.appDrive)) return true;
  return false;
}

// 从移动磁盘提醒卡片的 id（例如 "volume:E:\\"）或 detail（例如 "MyUSB (E:\\)"）中安全提取盘符。
// 严格经过 normalizeDriveLetter 校验，拒绝非法字符、路径穿越与 UNC 路径。
inline std::optional<char> parseVolumeNoticeDriveLetter(
    std::wstring_view cardId,
    std::wstring_view cardDetail = {}) {
  auto tryParseWideToken = [](std::wstring_view token) -> std::optional<char> {
    if (token.empty() || token.size() > 8) return std::nullopt;
    std::string ascii;
    ascii.reserve(token.size());
    for (wchar_t ch : token) {
      if (ch < 0x20 || ch >= 0x7F) return std::nullopt;
      ascii.push_back(static_cast<char>(ch));
    }
    char letter = 0;
    DriveValidationError err = DriveValidationError::Ok;
    if (normalizeDriveLetter(ascii, letter, err)) {
      return letter;
    }
    return std::nullopt;
  };

  if (cardId.starts_with(L"volume:")) {
    if (auto letter = tryParseWideToken(cardId.substr(7))) {
      return letter;
    }
  }
  if (!cardDetail.empty()) {
    if (auto direct = tryParseWideToken(cardDetail)) {
      return direct;
    }
    const size_t open = cardDetail.rfind(L'(');
    const size_t close = cardDetail.rfind(L')');
    if (open != std::wstring_view::npos && close != std::wstring_view::npos && close > open + 1) {
      if (auto inner = tryParseWideToken(cardDetail.substr(open + 1, close - open - 1))) {
        return inner;
      }
    }
  }
  return std::nullopt;
}

struct VolumeNoticeActionBinding {
  bool canOpen = false;
  bool canEject = false;
  char driveLetter = 0;
  std::wstring driveRoot;
};

// 判定移动磁盘提醒卡片应绑定的后端动作：
// 仅在设备已连接且解析出有效盘符时允许打开；弹出动作额外强制禁止受保护系统盘（如 C:）。
inline VolumeNoticeActionBinding resolveVolumeNoticeActions(
    bool isVolumeDevice,
    bool connected,
    std::wstring_view cardId,
    std::wstring_view cardDetail = {},
    const SystemDriveContext& sysCtx = {}) {
  VolumeNoticeActionBinding out{};
  if (!isVolumeDevice || !connected) return out;
  auto letter = parseVolumeNoticeDriveLetter(cardId, cardDetail);
  if (!letter) return out;
  out.driveLetter = *letter;
  out.driveRoot = canonicalDriveRootWide(*letter);
  out.canOpen = true;
  out.canEject = !isProtectedSystemDrive(*letter, sysCtx);
  return out;
}

struct UsbEventFeedback {
  bool succeeded = false;
  bool shouldShowNotice = false;
  std::wstring title;
  std::wstring detail;
  std::wstring statusValue;
  std::string errorCode;
};

// 解析 usbOpen / usbEject 内部事件响应与异常：
// 失败或异常时绝不静默吞错，必须构造真实中文失败提示与错误码反馈给用户。
[[nodiscard]] inline UsbEventFeedback evaluateUsbEventOutcome(
    bool isEject,
    bool responseSuccess,
    std::wstring_view responseMessage,
    std::string_view responseErrorCode,
    std::wstring_view driveHint = {},
    std::wstring_view exceptionDetail = {}) {
  UsbEventFeedback out{};
  if (responseSuccess && exceptionDetail.empty()) {
    out.succeeded = true;
    out.shouldShowNotice = false;
    return out;
  }
  out.succeeded = false;
  out.shouldShowNotice = true;
  out.title = isEject ? L"安全弹出失败" : L"打开移动磁盘失败";
  out.statusValue = L"操作失败";
  if (!responseErrorCode.empty()) {
    out.errorCode = std::string(responseErrorCode);
  } else if (!exceptionDetail.empty()) {
    out.errorCode = "USB_ACTION_EXCEPTION";
  } else {
    out.errorCode = isEject ? "USB_EJECT_FAILED" : "USB_OPEN_FAILED";
  }
  if (!responseMessage.empty()) {
    out.detail = std::wstring(responseMessage);
  } else if (!exceptionDetail.empty()) {
    out.detail = (isEject ? L"弹出磁盘时发生异常：" : L"打开磁盘时发生异常：") +
                 std::wstring(exceptionDetail);
  } else if (!driveHint.empty()) {
    out.detail = (isEject ? L"无法安全弹出移动磁盘 " : L"无法打开移动磁盘 ") +
                 std::wstring(driveHint);
  } else {
    out.detail = isEject ? L"无法安全弹出移动磁盘，请检查是否有程序正在占用"
                         : L"无法打开移动磁盘，请确认设备仍已连接";
  }
  return out;
}

inline DriveValidationError checkEjectSafety(char driveLetter,
                                             const SystemDriveContext& ctx,
                                             const RemovableDriveInfo* info,
                                             std::string* outMessageZh = nullptr) {
  if (isProtectedSystemDrive(driveLetter, ctx)) {
    if (outMessageZh) {
      *outMessageZh = "安全拦截：禁止弹出系统盘或受保护盘符 " +
                      canonicalDriveRoot(driveLetter);
    }
    return DriveValidationError::SystemDriveProtected;
  }
  if (!info) {
    if (outMessageZh) {
      *outMessageZh = "未找到可移动盘符 " + canonicalDriveRoot(driveLetter);
    }
    return DriveValidationError::DriveNotFound;
  }
  if (info->isSystemDrive || info->isWindowsDrive || info->isBootDrive) {
    if (outMessageZh) {
      *outMessageZh = "安全拦截：目标卷属于系统/引导分区，禁止弹出";
    }
    return DriveValidationError::SystemDriveProtected;
  }
  if (!info->isRemovable || !info->ejectable) {
    if (outMessageZh) {
      *outMessageZh = "目标盘符 " + canonicalDriveRoot(driveLetter) +
                      " 不是可安全弹出的可移动 USB 卷";
    }
    return DriveValidationError::NotRemovable;
  }
  return DriveValidationError::Ok;
}

struct UsbActionResult {
  bool ok = false;
  std::string driveRoot;
  std::string method = "none";  // "cm_eject" | "ioctl_eject" | "explorer" | "none"
  std::string errorCode;
  uint32_t systemError = 0;
  uint32_t vetoType = 0;
  std::string vetoName;
  std::string messageZh;
  std::string messageEn;
};

struct UsbBackendAdapter {
  std::function<SystemDriveContext()> getSystemContext;
  std::function<std::vector<RemovableDriveInfo>()> enumerateDrives;
  std::function<UsbActionResult(char driveLetter)> ejectDrive;
  std::function<UsbActionResult(char driveLetter)> openInExplorer;
};

class UsbActionDispatcher {
 public:
  explicit UsbActionDispatcher(UsbBackendAdapter adapter)
      : adapter_(std::move(adapter)) {}

  std::vector<RemovableDriveInfo> listRemovableDrives() const {
    if (!adapter_.enumerateDrives) return {};
    const auto ctx = adapter_.getSystemContext ? adapter_.getSystemContext()
                                               : SystemDriveContext{};
    auto drives = adapter_.enumerateDrives();
    for (auto& d : drives) {
      d.driveLetter = toUpperAsciiChar(d.driveLetter);
      if (d.driveLetter >= 'A' && d.driveLetter <= 'Z') {
        d.rootPath = canonicalDriveRoot(d.driveLetter);
      }
      if (isProtectedSystemDrive(d.driveLetter, ctx)) {
        d.isSystemDrive = true;
        d.ejectable = false;
      } else {
        d.ejectable = d.isRemovable && !d.isSystemDrive && !d.isWindowsDrive &&
                      !d.isBootDrive;
      }
    }
    return drives;
  }

  UsbActionResult eject(std::string_view rawDrive) const {
    UsbActionResult res{};
    char letter = 0;
    DriveValidationError err = DriveValidationError::Ok;
    if (!normalizeDriveLetter(rawDrive, letter, err, &res.messageZh)) {
      res.ok = false;
      res.errorCode = std::string(driveValidationCode(err));
      res.messageEn = "Invalid drive specifier";
      return res;
    }
    res.driveRoot = canonicalDriveRoot(letter);

    const auto ctx = adapter_.getSystemContext ? adapter_.getSystemContext()
                                               : SystemDriveContext{};
    // Always enforce system drive protection BEFORE touching any backend.
    if (isProtectedSystemDrive(letter, ctx)) {
      res.ok = false;
      res.errorCode = std::string(
          driveValidationCode(DriveValidationError::SystemDriveProtected));
      res.messageZh = "安全拦截：禁止弹出系统盘或受保护盘符 " + res.driveRoot;
      res.messageEn = "Refused to eject protected system drive " + res.driveRoot;
      return res;
    }

    const auto drives = listRemovableDrives();
    const RemovableDriveInfo* found = nullptr;
    for (const auto& d : drives) {
      if (d.driveLetter == letter) {
        found = &d;
        break;
      }
    }

    const auto safety = checkEjectSafety(letter, ctx, found, &res.messageZh);
    if (safety != DriveValidationError::Ok) {
      res.ok = false;
      res.errorCode = std::string(driveValidationCode(safety));
      res.messageEn = "Drive failed eject safety validation";
      return res;
    }

    if (!adapter_.ejectDrive) {
      res.ok = false;
      res.errorCode = "BACKEND_UNAVAILABLE";
      res.messageZh = "USB 弹出后端不可用";
      res.messageEn = "USB eject backend unavailable";
      return res;
    }

    auto backendRes = adapter_.ejectDrive(letter);
    if (backendRes.driveRoot.empty()) backendRes.driveRoot = res.driveRoot;
    if (!backendRes.ok && backendRes.errorCode.empty()) {
      backendRes.errorCode = "EJECT_FAILED";
    }
    return backendRes;
  }

  UsbActionResult openDrive(std::string_view rawDrive) const {
    UsbActionResult res{};
    char letter = 0;
    DriveValidationError err = DriveValidationError::Ok;
    if (!normalizeDriveLetter(rawDrive, letter, err, &res.messageZh)) {
      res.ok = false;
      res.errorCode = std::string(driveValidationCode(err));
      res.messageEn = "Invalid drive specifier";
      return res;
    }
    res.driveRoot = canonicalDriveRoot(letter);

    const auto drives = listRemovableDrives();
    bool exists = false;
    for (const auto& d : drives) {
      if (d.driveLetter == letter && d.isRemovable) {
        exists = true;
        break;
      }
    }
    if (!exists) {
      res.ok = false;
      res.errorCode =
          std::string(driveValidationCode(DriveValidationError::DriveNotFound));
      res.messageZh = "未找到可移动盘符 " + res.driveRoot;
      res.messageEn = "Removable drive not found: " + res.driveRoot;
      return res;
    }

    if (!adapter_.openInExplorer) {
      res.ok = false;
      res.errorCode = "BACKEND_UNAVAILABLE";
      res.messageZh = "资源管理器后端不可用";
      res.messageEn = "Explorer backend unavailable";
      return res;
    }

    auto backendRes = adapter_.openInExplorer(letter);
    if (backendRes.driveRoot.empty()) backendRes.driveRoot = res.driveRoot;
    return backendRes;
  }

 private:
  UsbBackendAdapter adapter_;
};

// ============================================================================
// Part 2: Windows Night Light CloudStore Binary State Codec (Pure C++23)
// ============================================================================

// Decodes Windows 10/11 Night Light enabled state from CloudStore
// bluelightreductionstate "Data" REG_BINARY blob.
// Returns std::nullopt if the blob is malformed or too short.
inline std::optional<bool> parseNightLightStateBlob(
    const std::vector<uint8_t>& data) noexcept {
  // Valid Windows CloudStore bluelightreductionstate blobs are at least 25 bytes
  // (off state ~41 bytes, on state ~43 bytes).
  if (data.size() < 25 || data.size() > 4096) return std::nullopt;
  // Byte 18 holds 0x15 when Night Light is ON (followed by 0x00, 0xCA, 0x14, 0x0E, 0x15, 0x00, ...),
  // and 0x13 when OFF. Verify header marker 0x02 at offset 0 and version byte 0x43 at offset 20..24.
  if (data[0] != 0x02u && data[0] != 0x43u) {
    // Check standard Windows 10/11 CloudStore signature: bytes 10..11 == 0x00,0xCA or 0x15/0x13 at [18]
    if (data[18] != 0x15u && data[18] != 0x13u) return std::nullopt;
  }
  if (data[18] == 0x15u) return true;
  if (data[18] == 0x13u) return false;
  return std::nullopt;
}

// Produces an updated CloudStore bluelightreductionstate binary blob for the
// desired Night Light state. Returns false if the source blob is malformed.
inline bool buildToggledNightLightBlob(const std::vector<uint8_t>& current,
                                       bool enable,
                                       std::vector<uint8_t>& outNext) {
  auto curState = parseNightLightStateBlob(current);
  if (!curState.has_value()) return false;
  if (*curState == enable) {
    outNext = current;
    return true;
  }

  if (enable) {
    // OFF (0x13, 41 bytes) -> ON (0x15, 43 bytes): insert {0x10, 0x00} at offset 23
    // and increment timestamp bytes [10..14] slightly so Windows picks up the change.
    if (current.size() < 25) return false;
    outNext.clear();
    outNext.reserve(current.size() + 2);
    outNext.insert(outNext.end(), current.begin(), current.begin() + 23);
    outNext[18] = 0x15u;
    outNext.push_back(0x10u);
    outNext.push_back(0x00u);
    outNext.insert(outNext.end(), current.begin() + 23, current.end());
  } else {
    // ON (0x15, 43 bytes) -> OFF (0x13, 41 bytes): remove 2 bytes at [23..24]
    if (current.size() < 27) return false;
    outNext.clear();
    outNext.reserve(current.size() - 2);
    outNext.insert(outNext.end(), current.begin(), current.begin() + 23);
    outNext[18] = 0x13u;
    outNext.insert(outNext.end(), current.begin() + 25, current.end());
  }

  // Bump CloudStore sequence counter at bytes 10..14 (little-endian carry)
  for (std::size_t idx = 10; idx <= 14 && idx < outNext.size(); ++idx) {
    if (outNext[idx] != 0xFFu) {
      ++outNext[idx];
      break;
    }
    outNext[idx] = 0x00u;
  }
  return true;
}

// ============================================================================
// Part 3: System Quick Toggle State Machine & Dispatcher
// ============================================================================

enum class SystemToggleKind : uint8_t {
  Bluetooth = 0,
  Wifi = 1,
  NightLight = 2,
  MicMute = 3,
  Count = 4,
};

inline constexpr std::size_t kToggleCount =
    static_cast<std::size_t>(SystemToggleKind::Count);

inline std::string_view toggleKindId(SystemToggleKind kind) noexcept {
  switch (kind) {
    case SystemToggleKind::Bluetooth: return "bluetooth";
    case SystemToggleKind::Wifi: return "wifi";
    case SystemToggleKind::NightLight: return "nightLight";
    case SystemToggleKind::MicMute: return "micMute";
    case SystemToggleKind::Count: break;
  }
  return "unknown";
}

inline std::string_view toggleKindLabelZh(SystemToggleKind kind) noexcept {
  switch (kind) {
    case SystemToggleKind::Bluetooth: return "蓝牙";
    case SystemToggleKind::Wifi: return "Wi-Fi";
    case SystemToggleKind::NightLight: return "夜间模式";
    case SystemToggleKind::MicMute: return "麦克风静音";
    case SystemToggleKind::Count: break;
  }
  return "未知开关";
}

inline std::optional<SystemToggleKind> parseSystemToggleTarget(
    std::string_view raw) {
  std::string lower;
  lower.reserve(raw.size());
  for (unsigned char c : raw) {
    if (c == ' ' || c == '\t' || c == '-' || c == '_') continue;
    lower.push_back(static_cast<char>(std::tolower(c)));
  }
  if (lower == "bluetooth" || lower == "bt") return SystemToggleKind::Bluetooth;
  if (lower == "wifi" || lower == "wlan") return SystemToggleKind::Wifi;
  if (lower == "nightlight" || lower == "nightmode" || lower == "bluelight") {
    return SystemToggleKind::NightLight;
  }
  if (lower == "micmute" || lower == "mic" || lower == "microphone") {
    return SystemToggleKind::MicMute;
  }
  return std::nullopt;
}

enum class ToggleMode : uint8_t {
  Query = 0,
  Toggle = 1,
  Enable = 2,
  Disable = 3,
};

inline std::optional<ToggleMode> parseToggleMode(std::string_view raw) {
  if (raw.empty()) return ToggleMode::Toggle;
  std::string lower;
  lower.reserve(raw.size());
  for (unsigned char c : raw) {
    lower.push_back(static_cast<char>(std::tolower(c)));
  }
  if (lower == "query" || lower == "status" || lower == "get") {
    return ToggleMode::Query;
  }
  if (lower == "toggle") return ToggleMode::Toggle;
  if (lower == "enable" || lower == "on" || lower == "true") {
    return ToggleMode::Enable;
  }
  if (lower == "disable" || lower == "off" || lower == "false") {
    return ToggleMode::Disable;
  }
  return std::nullopt;
}

struct SystemToggleStatus {
  SystemToggleKind kind = SystemToggleKind::Bluetooth;
  bool supported = false;
  bool available = false;
  std::optional<bool> enabled;
  std::string state = "unavailable";  // "on" | "off" | "unsupported" | "unavailable"
  std::string errorCode;
  uint32_t systemError = 0;
  std::string messageZh;
};

struct SystemToggleResult {
  bool ok = false;
  std::string target;
  std::optional<bool> previousEnabled;
  std::optional<bool> currentEnabled;
  std::string state = "unavailable";
  std::string errorCode;
  uint32_t systemError = 0;
  std::string messageZh;
  std::string messageEn;
};

struct SystemToggleBackendAdapter {
  std::function<SystemToggleStatus(SystemToggleKind kind)> queryStatus;
  std::function<SystemToggleResult(SystemToggleKind kind, bool desiredEnabled)> setEnabled;
};

class SystemToggleDispatcher {
 public:
  explicit SystemToggleDispatcher(SystemToggleBackendAdapter adapter)
      : adapter_(std::move(adapter)) {}

  SystemToggleStatus query(SystemToggleKind kind) const {
    if (!adapter_.queryStatus) {
      SystemToggleStatus st{};
      st.kind = kind;
      st.supported = false;
      st.available = false;
      st.state = "unsupported";
      st.errorCode = "BACKEND_UNAVAILABLE";
      st.messageZh = "系统开关后端不可用";
      return st;
    }
    auto st = adapter_.queryStatus(kind);
    st.kind = kind;
    if (!st.supported) {
      st.available = false;
      st.enabled.reset();
      st.state = "unsupported";
    } else if (!st.available || !st.enabled.has_value()) {
      st.available = false;
      st.enabled.reset();
      st.state = "unavailable";
    } else {
      st.state = *st.enabled ? "on" : "off";
    }
    return st;
  }

  std::array<SystemToggleStatus, kToggleCount> queryAll() const {
    std::array<SystemToggleStatus, kToggleCount> all{};
    for (std::size_t i = 0; i < kToggleCount; ++i) {
      all[i] = query(static_cast<SystemToggleKind>(i));
    }
    return all;
  }

  SystemToggleResult execute(std::string_view rawTarget,
                             std::string_view rawMode) const {
    SystemToggleResult res{};
    auto kind = parseSystemToggleTarget(rawTarget);
    if (!kind) {
      res.ok = false;
      res.target = std::string(rawTarget);
      res.errorCode = "INVALID_TARGET";
      res.messageZh = "不支持的系统开关目标：" + std::string(rawTarget);
      res.messageEn = "Unsupported system toggle target: " + std::string(rawTarget);
      return res;
    }
    auto mode = parseToggleMode(rawMode);
    if (!mode) {
      res.ok = false;
      res.target = std::string(toggleKindId(*kind));
      res.errorCode = "INVALID_ACTION";
      res.messageZh = "不支持的开关动作：" + std::string(rawMode);
      res.messageEn = "Unsupported toggle action: " + std::string(rawMode);
      return res;
    }

    res.target = std::string(toggleKindId(*kind));
    const auto cur = query(*kind);
    res.previousEnabled = cur.enabled;
    res.currentEnabled = cur.enabled;
    res.state = cur.state;

    if (!cur.supported) {
      res.ok = false;
      res.errorCode = cur.errorCode.empty() ? "UNSUPPORTED_FEATURE" : cur.errorCode;
      res.systemError = cur.systemError;
      res.messageZh = cur.messageZh.empty()
                          ? (std::string(toggleKindLabelZh(*kind)) + " 在当前设备上不受支持")
                          : cur.messageZh;
      res.messageEn = res.target + " is not supported on this device";
      return res;
    }
    if (!cur.available || !cur.enabled.has_value()) {
      res.ok = false;
      res.errorCode = cur.errorCode.empty() ? "HARDWARE_UNAVAILABLE" : cur.errorCode;
      res.systemError = cur.systemError;
      res.messageZh = cur.messageZh.empty()
                          ? (std::string(toggleKindLabelZh(*kind)) + " 当前不可用")
                          : cur.messageZh;
      res.messageEn = res.target + " is currently unavailable";
      return res;
    }

    if (*mode == ToggleMode::Query) {
      res.ok = true;
      res.messageZh = std::string(toggleKindLabelZh(*kind)) +
                      (*cur.enabled ? " 当前已开启" : " 当前已关闭");
      res.messageEn = res.target + (*cur.enabled ? " is enabled" : " is disabled");
      return res;
    }

    const bool desired =
        (*mode == ToggleMode::Enable)   ? true
        : (*mode == ToggleMode::Disable) ? false
                                         : !(*cur.enabled);

    if (!adapter_.setEnabled) {
      res.ok = false;
      res.errorCode = "BACKEND_UNAVAILABLE";
      res.messageZh = "系统开关执行器不可用";
      res.messageEn = "System toggle executor unavailable";
      return res;
    }

    auto execRes = adapter_.setEnabled(*kind, desired);
    execRes.target = res.target;
    execRes.previousEnabled = cur.enabled;
    if (!execRes.ok) {
      if (execRes.errorCode.empty()) execRes.errorCode = "TOGGLE_FAILED";
      if (!execRes.currentEnabled.has_value()) execRes.currentEnabled = cur.enabled;
      execRes.state = execRes.currentEnabled.has_value()
                          ? (*execRes.currentEnabled ? "on" : "off")
                          : "unavailable";
      return execRes;
    }

    // Never allow a backend to claim ok=true while leaving currentEnabled unset
    // or contradictory to desired state.
    if (!execRes.currentEnabled.has_value() || *execRes.currentEnabled != desired) {
      execRes.ok = false;
      execRes.errorCode = "STATE_VERIFICATION_FAILED";
      execRes.state = execRes.currentEnabled.has_value()
                          ? (*execRes.currentEnabled ? "on" : "off")
                          : "unavailable";
      execRes.messageZh = std::string(toggleKindLabelZh(*kind)) + " 状态切换未生效";
      execRes.messageEn = "System toggle did not reach requested state";
      return execRes;
    }

    execRes.state = *execRes.currentEnabled ? "on" : "off";
    if (execRes.messageZh.empty()) {
      execRes.messageZh = std::string(toggleKindLabelZh(*kind)) +
                          (*execRes.currentEnabled ? " 已开启" : " 已关闭");
    }
    if (execRes.messageEn.empty()) {
      execRes.messageEn = res.target +
                          (*execRes.currentEnabled ? " enabled" : " disabled");
    }
    return execRes;
  }

 private:
  SystemToggleBackendAdapter adapter_;
};

// ============================================================================
// Part 4: Portable JSON Serialization Helpers
// ============================================================================

inline backup::JsonValue driveToJsonValue(const RemovableDriveInfo& d) {
  backup::JsonValue::Object o;
  o["driveLetter"] = backup::JsonValue(
      d.driveLetter ? std::string(1, d.driveLetter) : std::string{});
  o["rootPath"] = backup::JsonValue(d.rootPath);
  o["volumeLabel"] = backup::JsonValue(d.volumeLabel);
  o["deviceInstanceId"] = backup::JsonValue(d.deviceInstanceId);
  o["busType"] = backup::JsonValue(d.busType);
  o["totalBytes"] = backup::JsonValue(static_cast<double>(d.totalBytes));
  o["freeBytes"] = backup::JsonValue(static_cast<double>(d.freeBytes));
  o["isRemovable"] = backup::JsonValue(d.isRemovable);
  o["isSystemDrive"] = backup::JsonValue(d.isSystemDrive);
  o["ejectable"] = backup::JsonValue(d.ejectable);
  return backup::JsonValue(std::move(o));
}

inline backup::JsonValue usbActionResultToJsonValue(const UsbActionResult& r) {
  backup::JsonValue::Object o;
  o["success"] = backup::JsonValue(r.ok);
  o["drive"] = backup::JsonValue(r.driveRoot);
  o["method"] = backup::JsonValue(r.method);
  if (!r.errorCode.empty()) o["errorCode"] = backup::JsonValue(r.errorCode);
  o["systemError"] = backup::JsonValue(static_cast<double>(r.systemError));
  if (r.vetoType != 0) o["vetoType"] = backup::JsonValue(static_cast<double>(r.vetoType));
  if (!r.vetoName.empty()) o["vetoName"] = backup::JsonValue(r.vetoName);
  o["message"] = backup::JsonValue(r.messageZh);
  return backup::JsonValue(std::move(o));
}

inline backup::JsonValue toggleStatusToJsonValue(const SystemToggleStatus& st) {
  backup::JsonValue::Object o;
  o["target"] = backup::JsonValue(std::string(toggleKindId(st.kind)));
  o["label"] = backup::JsonValue(std::string(toggleKindLabelZh(st.kind)));
  o["supported"] = backup::JsonValue(st.supported);
  o["available"] = backup::JsonValue(st.available);
  if (st.enabled.has_value()) {
    o["enabled"] = backup::JsonValue(*st.enabled);
  } else {
    o["enabled"] = backup::JsonValue(nullptr);
  }
  o["state"] = backup::JsonValue(st.state);
  if (!st.errorCode.empty()) o["errorCode"] = backup::JsonValue(st.errorCode);
  o["systemError"] = backup::JsonValue(static_cast<double>(st.systemError));
  if (!st.messageZh.empty()) o["message"] = backup::JsonValue(st.messageZh);
  return backup::JsonValue(std::move(o));
}

inline backup::JsonValue toggleResultToJsonValue(const SystemToggleResult& r) {
  backup::JsonValue::Object o;
  o["success"] = backup::JsonValue(r.ok);
  o["target"] = backup::JsonValue(r.target);
  if (r.previousEnabled.has_value()) {
    o["previousEnabled"] = backup::JsonValue(*r.previousEnabled);
  } else {
    o["previousEnabled"] = backup::JsonValue(nullptr);
  }
  if (r.currentEnabled.has_value()) {
    o["currentEnabled"] = backup::JsonValue(*r.currentEnabled);
  } else {
    o["currentEnabled"] = backup::JsonValue(nullptr);
  }
  o["state"] = backup::JsonValue(r.state);
  if (!r.errorCode.empty()) o["errorCode"] = backup::JsonValue(r.errorCode);
  o["systemError"] = backup::JsonValue(static_cast<double>(r.systemError));
  o["message"] = backup::JsonValue(r.messageZh);
  return backup::JsonValue(std::move(o));
}

}  // namespace island::usb_system
