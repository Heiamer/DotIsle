#include "usb_system_win32.h"
#include "utf8_util.h"

#ifdef _WIN32

#include <windows.h>
#include <winioctl.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <shellapi.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <bluetoothapis.h>

#if !defined(_MSC_VER)
extern "C" CONFIGRET WINAPI CM_Get_Device_Interface_PropertyW(
    LPCWSTR pszDeviceInterface, const DEVPROPKEY* PropertyKey,
    DEVPROPTYPE* PropertyType, PBYTE PropertyBuffer,
    PULONG PropertyBufferSize, ULONG ulFlags);
#endif

#if defined(__has_include)
#if __has_include(<winrt/Windows.Devices.Radios.h>)
#define DOTISLE_HAS_WINRT_RADIOS 1
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Radios.h>
#endif
#endif

#include <chrono>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace island::usb_system {
namespace {

struct ScopedWinHandle {
  HANDLE h = INVALID_HANDLE_VALUE;
  ScopedWinHandle() = default;
  explicit ScopedWinHandle(HANDLE handle) noexcept : h(handle) {}
  ~ScopedWinHandle() {
    if (h != nullptr && h != INVALID_HANDLE_VALUE) CloseHandle(h);
  }
  ScopedWinHandle(const ScopedWinHandle&) = delete;
  ScopedWinHandle& operator=(const ScopedWinHandle&) = delete;
  bool valid() const noexcept { return h != nullptr && h != INVALID_HANDLE_VALUE; }
};

struct ScopedRegKey {
  HKEY key = nullptr;
  ScopedRegKey() = default;
  ~ScopedRegKey() {
    if (key) RegCloseKey(key);
  }
  ScopedRegKey(const ScopedRegKey&) = delete;
  ScopedRegKey& operator=(const ScopedRegKey&) = delete;
};

template <typename T>
struct ComReleaser {
  T* ptr = nullptr;
  ComReleaser() = default;
  ~ComReleaser() {
    if (ptr) ptr->Release();
  }
  ComReleaser(const ComReleaser&) = delete;
  ComReleaser& operator=(const ComReleaser&) = delete;
  ComReleaser(ComReleaser&& other) noexcept : ptr(other.ptr) { other.ptr = nullptr; }
  ComReleaser& operator=(ComReleaser&& other) noexcept {
    if (this != &other) {
      if (ptr) ptr->Release();
      ptr = other.ptr;
      other.ptr = nullptr;
    }
    return *this;
  }
  T* operator->() const noexcept { return ptr; }
  explicit operator bool() const noexcept { return ptr != nullptr; }
};

std::string wideToUtf8(std::wstring_view ws) {
  return island::utf8::wideToUtf8(ws);
}

std::wstring utf8ToWide(std::string_view s) {
  return island::utf8::utf8ToWide(s);
}

char extractDriveLetterFromWidePath(std::wstring_view path) noexcept {
  if (path.size() >= 2 && path[1] == L':') {
    const wchar_t ch = path[0];
    if ((ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z')) {
      return toUpperAsciiChar(static_cast<char>(ch));
    }
  }
  return 0;
}

SystemDriveContext querySystemDriveContextWin32() {
  SystemDriveContext ctx{};
  ctx.systemDrive = 0;
  ctx.windowsDrive = 0;
  ctx.bootDrive = 0;

  wchar_t winDir[MAX_PATH]{};
  if (GetSystemWindowsDirectoryW(winDir, ARRAYSIZE(winDir)) > 0) {
    if (char d = extractDriveLetterFromWidePath(winDir); d != 0) {
      ctx.windowsDrive = d;
      ctx.systemDrive = d;
      ctx.bootDrive = d;
    }
  }

  wchar_t sysDir[MAX_PATH]{};
  if (GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir)) > 0) {
    if (char d = extractDriveLetterFromWidePath(sysDir); d != 0) {
      if (ctx.windowsDrive == 0) ctx.windowsDrive = d;
      ctx.bootDrive = d;
    }
  }

  wchar_t sysEnv[64]{};
  if (GetEnvironmentVariableW(L"SystemDrive", sysEnv, ARRAYSIZE(sysEnv)) > 0) {
    if (char d = extractDriveLetterFromWidePath(sysEnv); d != 0) {
      ctx.systemDrive = d;
      if (ctx.bootDrive == 0) ctx.bootDrive = d;
    }
  }

  if (ctx.bootDrive == 0) {
    ctx.bootDrive = ctx.windowsDrive != 0 ? ctx.windowsDrive : ctx.systemDrive;
  }
  if (ctx.windowsDrive == 0) ctx.windowsDrive = ctx.systemDrive;
  if (ctx.systemDrive == 0) ctx.systemDrive = ctx.windowsDrive;

  wchar_t exePath[MAX_PATH]{};
  if (GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath)) > 0) {
    if (char d = extractDriveLetterFromWidePath(exePath); d != 0) {
      ctx.appDrive = d;
    }
  }
  return ctx;
}

std::vector<RemovableDriveInfo> enumerateRemovableDrivesWin32() {
  std::vector<RemovableDriveInfo> result;
  const auto ctx = querySystemDriveContextWin32();
  const DWORD mask = GetLogicalDrives();
  if (mask == 0) return result;

  DWORD oldErrMode = 0;
  SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &oldErrMode);

  for (int i = 0; i < 26; ++i) {
    if ((mask & (1u << i)) == 0) continue;
    const char letter = static_cast<char>('A' + i);
    wchar_t root[]{static_cast<wchar_t>(L'A' + i), L':', L'\\', L'\0'};
    const UINT driveType = GetDriveTypeW(root);
    if (driveType != DRIVE_REMOVABLE) continue;

    RemovableDriveInfo info{};
    info.driveLetter = letter;
    info.rootPath = canonicalDriveRoot(letter);
    info.busType = "usb";
    info.isRemovable = true;
    info.isSystemDrive = isProtectedSystemDrive(letter, ctx);
    info.isWindowsDrive = (letter == ctx.windowsDrive);
    info.isBootDrive = (letter == ctx.bootDrive);
    info.ejectable = info.isRemovable && !info.isSystemDrive &&
                     !info.isWindowsDrive && !info.isBootDrive;

    wchar_t labelBuf[MAX_PATH + 1]{};
    if (GetVolumeInformationW(root, labelBuf, ARRAYSIZE(labelBuf), nullptr,
                              nullptr, nullptr, nullptr, 0) &&
        labelBuf[0] != L'\0') {
      info.volumeLabel = wideToUtf8(labelBuf);
    }

    ULARGE_INTEGER freeAvail{}, totalBytes{}, totalFree{};
    if (GetDiskFreeSpaceExW(root, &freeAvail, &totalBytes, &totalFree)) {
      info.totalBytes = totalBytes.QuadPart;
      info.freeBytes = totalFree.QuadPart;
    }

    result.push_back(std::move(info));
  }

  SetThreadErrorMode(oldErrMode, nullptr);
  return result;
}

static constexpr GUID kDiskInterfaceGuid{
    0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}};

bool findRemovableDevInstForDiskNumber(ULONG targetDeviceNumber,
                                       DEVINST& outDevInst) {
  outDevInst = 0;
  GUID diskGuid = kDiskInterfaceGuid;
  ULONG listLen = 0;
  if (CM_Get_Device_Interface_List_SizeW(
          &listLen, &diskGuid, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) !=
          CR_SUCCESS ||
      listLen == 0 || listLen > 131072) {
    return false;
  }

  std::vector<wchar_t> paths(listLen + 1, L'\0');
  if (CM_Get_Device_Interface_ListW(
          &diskGuid, nullptr, paths.data(), listLen,
          CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) {
    return false;
  }

  for (const wchar_t* path = paths.data(); *path != L'\0';
       path += wcslen(path) + 1) {
    ScopedWinHandle hDisk(CreateFileW(
        path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
        nullptr));
    if (!hDisk.valid()) continue;

    STORAGE_DEVICE_NUMBER sdn{};
    DWORD returned = 0;
    if (!DeviceIoControl(hDisk.h, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0,
                         &sdn, sizeof(sdn), &returned, nullptr)) {
      continue;
    }
    if (sdn.DeviceType != FILE_DEVICE_DISK ||
        sdn.DeviceNumber != targetDeviceNumber) {
      continue;
    }

    wchar_t instanceId[MAX_DEVICE_ID_LEN]{};
    ULONG propSize = sizeof(instanceId);
    DEVPROPTYPE propType = 0;
    if (CM_Get_Device_Interface_PropertyW(
            path, &DEVPKEY_Device_InstanceId, &propType,
            reinterpret_cast<PBYTE>(instanceId), &propSize, 0) != CR_SUCCESS ||
        propType != DEVPROP_TYPE_STRING) {
      continue;
    }

    DEVINST node = 0;
    if (CM_Locate_DevNodeW(&node, instanceId, CM_LOCATE_DEVNODE_NORMAL) !=
        CR_SUCCESS) {
      continue;
    }

    // Walk up the device tree to find the removable ancestor (usually USBSTOR parent).
    DEVINST cur = node;
    for (int depth = 0; depth < 6; ++depth) {
      ULONG status = 0;
      ULONG problem = 0;
      if (CM_Get_DevNode_Status(&status, &problem, cur, 0) == CR_SUCCESS &&
          (status & DN_REMOVABLE) != 0) {
        outDevInst = cur;
        return true;
      }
      DEVINST parent = 0;
      if (CM_Get_Parent(&parent, cur, 0) != CR_SUCCESS || parent == 0) break;
      cur = parent;
    }
  }
  return false;
}

UsbActionResult ejectRemovableDriveWin32(char driveLetter) {
  UsbActionResult res{};
  res.driveRoot = canonicalDriveRoot(driveLetter);

  // Defense-in-depth: re-verify drive type on OS before opening volume handle.
  const std::wstring rootW = utf8ToWide(res.driveRoot);
  if (GetDriveTypeW(rootW.c_str()) != DRIVE_REMOVABLE) {
    res.ok = false;
    res.errorCode = "DRIVE_NOT_REMOVABLE";
    res.messageZh = "目标盘符 " + res.driveRoot + " 不是可移动驱动器";
    res.messageEn = "Target drive is not removable";
    return res;
  }

  const std::wstring volPath = utf8ToWide(canonicalVolumeDevicePath(driveLetter));
  ScopedWinHandle hVol(CreateFileW(
      volPath.c_str(), GENERIC_READ | GENERIC_WRITE,
      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
  if (!hVol.valid()) {
    hVol.h = CreateFileW(volPath.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_EXISTING, 0, nullptr);
  }
  if (!hVol.valid()) {
    const DWORD err = GetLastError();
    res.ok = false;
    res.errorCode = "OPEN_VOLUME_FAILED";
    res.systemError = static_cast<uint32_t>(err);
    res.messageZh = "无法打开卷句柄 " + res.driveRoot + "（错误码 " +
                    std::to_string(err) + "）";
    res.messageEn = "Failed to open volume handle";
    return res;
  }

  // Try PnP CM_Request_Device_EjectW first (safely removes USB device node).
  STORAGE_DEVICE_NUMBER sdn{};
  DWORD bytesReturned = 0;
  if (DeviceIoControl(hVol.h, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &sdn,
                      sizeof(sdn), &bytesReturned, nullptr) &&
      sdn.DeviceType == FILE_DEVICE_DISK) {
    DEVINST removableNode = 0;
    if (findRemovableDevInstForDiskNumber(sdn.DeviceNumber, removableNode)) {
      // Close our volume handle before requesting PnP eject so we don't veto ourselves.
      CloseHandle(hVol.h);
      hVol.h = INVALID_HANDLE_VALUE;

      PNP_VETO_TYPE vetoType = PNP_VetoTypeUnknown;
      wchar_t vetoName[MAX_PATH]{};
      const CONFIGRET cr = CM_Request_Device_EjectW(
          removableNode, &vetoType, vetoName, ARRAYSIZE(vetoName), 0);
      if (cr == CR_SUCCESS && vetoType == PNP_VetoTypeUnknown) {
        res.ok = true;
        res.method = "cm_eject";
        res.messageZh = "已安全弹出 " + res.driveRoot;
        res.messageEn = "Safely ejected " + res.driveRoot;
        return res;
      }
      if (cr == CR_REMOVE_VETOED || vetoType != PNP_VetoTypeUnknown) {
        res.ok = false;
        res.method = "cm_eject";
        res.errorCode = "EJECT_VETOED";
        res.systemError = static_cast<uint32_t>(cr);
        res.vetoType = static_cast<uint32_t>(vetoType);
        res.vetoName = wideToUtf8(vetoName);
        res.messageZh = "安全弹出被系统拒绝，设备可能正在被占用";
        if (!res.vetoName.empty()) {
          res.messageZh += "（" + res.vetoName + "）";
        }
        res.messageEn = "Device eject was vetoed";
        return res;
      }
      // Reopen volume handle to try IOCTL fallback if CM_Request_Device_EjectW failed
      // for a non-veto reason (e.g. CR_NOT_DISABLEABLE on certain card readers).
      hVol.h = CreateFileW(volPath.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    }
  }

  if (!hVol.valid()) {
    const DWORD err = GetLastError();
    res.ok = false;
    res.method = "ioctl_eject";
    res.errorCode = "EJECT_FAILED";
    res.systemError = static_cast<uint32_t>(err);
    res.messageZh = "无法重新打开卷执行弹出（错误码 " + std::to_string(err) + "）";
    res.messageEn = "Failed to reopen volume for IOCTL eject";
    return res;
  }

  // Fallback: lock volume -> dismount -> allow media removal -> IOCTL_STORAGE_EJECT_MEDIA
  DWORD dummy = 0;
  if (!DeviceIoControl(hVol.h, FSCTL_LOCK_VOLUME, nullptr, 0, nullptr, 0,
                       &dummy, nullptr)) {
    const DWORD err = GetLastError();
    res.ok = false;
    res.method = "ioctl_eject";
    res.errorCode = "VOLUME_LOCK_FAILED";
    res.systemError = static_cast<uint32_t>(err);
    res.messageZh = "无法锁定卷 " + res.driveRoot + "，可能有文件正在使用（错误码 " +
                    std::to_string(err) + "）";
    res.messageEn = "Failed to lock volume before eject";
    return res;
  }

  DeviceIoControl(hVol.h, FSCTL_DISMOUNT_VOLUME, nullptr, 0, nullptr, 0, &dummy,
                  nullptr);
  PREVENT_MEDIA_REMOVAL pmr{};
  pmr.PreventMediaRemoval = FALSE;
  DeviceIoControl(hVol.h, IOCTL_STORAGE_MEDIA_REMOVAL, &pmr, sizeof(pmr),
                  nullptr, 0, &dummy, nullptr);

  if (!DeviceIoControl(hVol.h, IOCTL_STORAGE_EJECT_MEDIA, nullptr, 0, nullptr,
                       0, &dummy, nullptr)) {
    const DWORD err = GetLastError();
    res.ok = false;
    res.method = "ioctl_eject";
    res.errorCode = "IOCTL_EJECT_FAILED";
    res.systemError = static_cast<uint32_t>(err);
    res.messageZh = "弹出介质失败（错误码 " + std::to_string(err) + "）";
    res.messageEn = "IOCTL_STORAGE_EJECT_MEDIA failed";
    return res;
  }

  res.ok = true;
  res.method = "ioctl_eject";
  res.messageZh = "已安全弹出 " + res.driveRoot;
  res.messageEn = "Safely ejected " + res.driveRoot;
  return res;
}

UsbActionResult openDriveInExplorerWin32(char driveLetter) {
  UsbActionResult res{};
  res.driveRoot = canonicalDriveRoot(driveLetter);
  res.method = "explorer";

  const std::wstring rootW = utf8ToWide(res.driveRoot);
  if (GetDriveTypeW(rootW.c_str()) != DRIVE_REMOVABLE) {
    res.ok = false;
    res.errorCode = "DRIVE_NOT_FOUND";
    res.messageZh = "未找到可移动盘符 " + res.driveRoot;
    res.messageEn = "Removable drive not found";
    return res;
  }

  const HINSTANCE inst =
      ShellExecuteW(nullptr, L"open", rootW.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  const auto code = reinterpret_cast<intptr_t>(inst);
  if (code <= 32) {
    res.ok = false;
    res.errorCode = "EXPLORER_OPEN_FAILED";
    res.systemError = static_cast<uint32_t>(code);
    res.messageZh = "打开资源管理器失败（返回码 " + std::to_string(code) + "）";
    res.messageEn = "ShellExecuteW failed to open drive";
    return res;
  }

  res.ok = true;
  res.messageZh = "已在资源管理器中打开 " + res.driveRoot;
  res.messageEn = "Opened " + res.driveRoot + " in Explorer";
  return res;
}

// ============================================================================
// System Quick Toggles: WinRT Radios (Bluetooth / Wi-Fi), Night Light, Mic Mute
// ============================================================================

#if defined(DOTISLE_HAS_WINRT_RADIOS)
SystemToggleStatus queryWinrtRadioStatus(SystemToggleKind kind,
                                         winrt::Windows::Devices::Radios::RadioKind targetRadioKind) {
  using namespace winrt::Windows::Devices::Radios;
  SystemToggleStatus st{};
  st.kind = kind;
  try {
    auto radios = Radio::GetRadiosAsync().get();
    for (uint32_t i = 0; i < radios.Size(); ++i) {
      auto radio = radios.GetAt(i);
      if (radio.Kind() != targetRadioKind) continue;
      st.supported = true;
      const auto state = radio.State();
      if (state == RadioState::On) {
        st.available = true;
        st.enabled = true;
        st.state = "on";
        return st;
      }
      if (state == RadioState::Off) {
        st.available = true;
        st.enabled = false;
        st.state = "off";
        return st;
      }
      st.available = false;
      st.state = "unavailable";
      st.errorCode = "HARDWARE_UNAVAILABLE";
      st.messageZh = std::string(toggleKindLabelZh(kind)) + " 无线电模块被硬件禁用或状态未知";
      return st;
    }
    st.supported = false;
    st.available = false;
    st.state = "unsupported";
    st.errorCode = "HARDWARE_UNAVAILABLE";
    st.messageZh = "未检测到 " + std::string(toggleKindLabelZh(kind)) + " 硬件适配器";
    return st;
  } catch (const winrt::hresult_error& e) {
    st.supported = false;
    st.available = false;
    st.state = "unavailable";
    st.errorCode = "RADIO_QUERY_FAILED";
    st.systemError = static_cast<uint32_t>(e.code());
    st.messageZh = std::string(toggleKindLabelZh(kind)) + " 状态查询失败";
    return st;
  } catch (...) {
    st.supported = false;
    st.available = false;
    st.state = "unavailable";
    st.errorCode = "RADIO_QUERY_FAILED";
    st.messageZh = std::string(toggleKindLabelZh(kind)) + " 状态查询异常";
    return st;
  }
}

SystemToggleResult setWinrtRadioEnabled(SystemToggleKind kind,
                                        winrt::Windows::Devices::Radios::RadioKind targetRadioKind,
                                        bool desiredEnabled) {
  using namespace winrt::Windows::Devices::Radios;
  SystemToggleResult res{};
  res.target = std::string(toggleKindId(kind));
  try {
    const auto access = Radio::RequestAccessAsync().get();
    if (access != RadioAccessStatus::Allowed) {
      res.ok = false;
      res.errorCode = "PERMISSION_DENIED";
      res.systemError = static_cast<uint32_t>(access);
      res.messageZh = "缺少控制 " + std::string(toggleKindLabelZh(kind)) + " 无线电开关的系统权限";
      res.messageEn = "Radio access denied by system or user";
      return res;
    }
    auto radios = Radio::GetRadiosAsync().get();
    for (uint32_t i = 0; i < radios.Size(); ++i) {
      auto radio = radios.GetAt(i);
      if (radio.Kind() != targetRadioKind) continue;
      const auto setRes =
          radio.SetStateAsync(desiredEnabled ? RadioState::On : RadioState::Off).get();
      if (setRes != RadioAccessStatus::Allowed) {
        res.ok = false;
        res.errorCode = "PERMISSION_DENIED";
        res.systemError = static_cast<uint32_t>(setRes);
        res.messageZh = std::string(toggleKindLabelZh(kind)) + " 状态切换被系统拒绝";
        res.messageEn = "Radio SetStateAsync was denied";
        return res;
      }
      const auto verified = radio.State();
      if (verified == RadioState::On || verified == RadioState::Off) {
        res.currentEnabled = (verified == RadioState::On);
        res.ok = (*res.currentEnabled == desiredEnabled);
        if (!res.ok) {
          res.errorCode = "STATE_VERIFICATION_FAILED";
          res.messageZh = std::string(toggleKindLabelZh(kind)) + " 切换后状态未生效";
          res.messageEn = "Radio state did not match requested state";
        }
        return res;
      }
      res.ok = false;
      res.errorCode = "HARDWARE_UNAVAILABLE";
      res.messageZh = std::string(toggleKindLabelZh(kind)) + " 切换后处于不可用状态";
      res.messageEn = "Radio entered unavailable state";
      return res;
    }
    res.ok = false;
    res.errorCode = "HARDWARE_UNAVAILABLE";
    res.messageZh = "未检测到 " + std::string(toggleKindLabelZh(kind)) + " 硬件适配器";
    res.messageEn = "Radio adapter not found";
    return res;
  } catch (const winrt::hresult_error& e) {
    res.ok = false;
    res.errorCode = "RADIO_SET_FAILED";
    res.systemError = static_cast<uint32_t>(e.code());
    res.messageZh = std::string(toggleKindLabelZh(kind)) + " 切换失败";
    res.messageEn = "WinRT Radio SetStateAsync threw HRESULT";
    return res;
  } catch (...) {
    res.ok = false;
    res.errorCode = "RADIO_SET_FAILED";
    res.messageZh = std::string(toggleKindLabelZh(kind)) + " 切换发生未知异常";
    res.messageEn = "WinRT Radio SetStateAsync threw unknown exception";
    return res;
  }
}
#endif

constexpr const wchar_t* kNightLightRegPath =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\DefaultAccount\\"
    L"Current\\default$windows.data.bluelightreduction.bluelightreductionstate\\"
    L"windows.data.bluelightreduction.bluelightreductionstate";

bool readNightLightBlobWin32(std::vector<uint8_t>& outBlob, DWORD& outErr) {
  outBlob.clear();
  outErr = ERROR_SUCCESS;
  ScopedRegKey hKey;
  const LSTATUS openSt = RegOpenKeyExW(
      HKEY_CURRENT_USER, kNightLightRegPath, 0, KEY_READ, &hKey.key);
  if (openSt != ERROR_SUCCESS) {
    outErr = static_cast<DWORD>(openSt);
    return false;
  }
  DWORD type = 0;
  DWORD size = 0;
  LSTATUS qSt = RegQueryValueExW(hKey.key, L"Data", nullptr, &type, nullptr, &size);
  if (qSt != ERROR_SUCCESS || type != REG_BINARY || size == 0 || size > 4096) {
    outErr = (qSt != ERROR_SUCCESS) ? static_cast<DWORD>(qSt) : ERROR_INVALID_DATA;
    return false;
  }
  outBlob.resize(size);
  qSt = RegQueryValueExW(hKey.key, L"Data", nullptr, &type, outBlob.data(), &size);
  if (qSt != ERROR_SUCCESS) {
    outErr = static_cast<DWORD>(qSt);
    outBlob.clear();
    return false;
  }
  outBlob.resize(size);
  return true;
}

SystemToggleStatus queryNightLightStatusWin32() {
  SystemToggleStatus st{};
  st.kind = SystemToggleKind::NightLight;
  std::vector<uint8_t> blob;
  DWORD err = ERROR_SUCCESS;
  if (!readNightLightBlobWin32(blob, err)) {
    st.supported = false;
    st.available = false;
    st.state = "unsupported";
    st.errorCode = "NIGHT_LIGHT_UNAVAILABLE";
    st.systemError = static_cast<uint32_t>(err);
    st.messageZh = "当前系统未初始化夜间模式状态键或不支持夜间模式";
    return st;
  }
  auto parsed = parseNightLightStateBlob(blob);
  if (!parsed.has_value()) {
    st.supported = false;
    st.available = false;
    st.state = "unavailable";
    st.errorCode = "NIGHT_LIGHT_DATA_INVALID";
    st.messageZh = "夜间模式状态数据格式不受支持";
    return st;
  }
  st.supported = true;
  st.available = true;
  st.enabled = *parsed;
  st.state = *parsed ? "on" : "off";
  return st;
}

SystemToggleResult setNightLightEnabledWin32(bool desiredEnabled) {
  SystemToggleResult res{};
  res.target = "nightLight";
  std::vector<uint8_t> blob;
  DWORD err = ERROR_SUCCESS;
  if (!readNightLightBlobWin32(blob, err)) {
    res.ok = false;
    res.errorCode = "NIGHT_LIGHT_UNAVAILABLE";
    res.systemError = static_cast<uint32_t>(err);
    res.messageZh = "无法读取夜间模式状态键（错误码 " + std::to_string(err) + "）";
    res.messageEn = "Failed to read Night Light CloudStore registry value";
    return res;
  }
  std::vector<uint8_t> nextBlob;
  if (!buildToggledNightLightBlob(blob, desiredEnabled, nextBlob)) {
    res.ok = false;
    res.errorCode = "NIGHT_LIGHT_DATA_INVALID";
    res.messageZh = "夜间模式状态数据格式异常，拒绝写入";
    res.messageEn = "Night Light binary blob format invalid";
    return res;
  }

  ScopedRegKey hKey;
  const LSTATUS openSt = RegOpenKeyExW(
      HKEY_CURRENT_USER, kNightLightRegPath, 0, KEY_SET_VALUE, &hKey.key);
  if (openSt != ERROR_SUCCESS) {
    res.ok = false;
    res.errorCode = "PERMISSION_DENIED";
    res.systemError = static_cast<uint32_t>(openSt);
    res.messageZh = "无权限写入夜间模式注册表键（错误码 " +
                    std::to_string(openSt) + "）";
    res.messageEn = "Failed to open Night Light registry key for write";
    return res;
  }
  const LSTATUS setSt = RegSetValueExW(
      hKey.key, L"Data", 0, REG_BINARY, nextBlob.data(),
      static_cast<DWORD>(nextBlob.size()));
  if (setSt != ERROR_SUCCESS) {
    res.ok = false;
    res.errorCode = "NIGHT_LIGHT_WRITE_FAILED";
    res.systemError = static_cast<uint32_t>(setSt);
    res.messageZh = "写入夜间模式状态失败（错误码 " + std::to_string(setSt) + "）";
    res.messageEn = "RegSetValueExW failed for Night Light";
    return res;
  }

  std::vector<uint8_t> verifyBlob;
  DWORD verifyErr = ERROR_SUCCESS;
  if (!readNightLightBlobWin32(verifyBlob, verifyErr)) {
    res.ok = false;
    res.errorCode = "NIGHT_LIGHT_READBACK_FAILED";
    res.systemError = static_cast<uint32_t>(verifyErr);
    res.messageZh = "夜间模式写入后无法回读注册表状态（错误码 " +
                    std::to_string(verifyErr) + "）";
    res.messageEn = "Failed to read back Night Light registry state after write";
    return res;
  }
  const auto persisted = parseNightLightStateBlob(verifyBlob);
  if (!persisted.has_value()) {
    res.ok = false;
    res.errorCode = "NIGHT_LIGHT_DATA_INVALID";
    res.messageZh = "夜间模式写入后回读到的状态数据无法解析";
    res.messageEn = "Night Light registry blob could not be parsed after write";
    return res;
  }
  if (*persisted != desiredEnabled) {
    res.ok = false;
    res.errorCode = "NIGHT_LIGHT_VERIFY_MISMATCH";
    res.currentEnabled = *persisted;
    res.messageZh = "夜间模式写入后回读状态与目标不一致";
    res.messageEn = "Night Light persisted state does not match the requested value";
    return res;
  }

  res.ok = true;
  res.currentEnabled = *persisted;
  return res;
}

ComReleaser<IAudioEndpointVolume> openDefaultCaptureEndpoint() {
  ComReleaser<IMMDeviceEnumerator> enumerator;
  ComReleaser<IMMDevice> device;
  ComReleaser<IAudioEndpointVolume> volume;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                              __uuidof(IMMDeviceEnumerator),
                              reinterpret_cast<void**>(&enumerator.ptr))) ||
      !enumerator) {
    return {};
  }
  if (FAILED(enumerator->GetDefaultAudioEndpoint(eCapture, eCommunications, &device.ptr)) ||
      !device) {
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device.ptr)) ||
        !device) {
      return {};
    }
  }
  if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                              reinterpret_cast<void**>(&volume.ptr)))) {
    return {};
  }
  return volume;
}

SystemToggleStatus queryMicMuteStatusWin32() {
  SystemToggleStatus st{};
  st.kind = SystemToggleKind::MicMute;
  auto ep = openDefaultCaptureEndpoint();
  if (!ep) {
    st.supported = false;
    st.available = false;
    st.state = "unavailable";
    st.errorCode = "HARDWARE_UNAVAILABLE";
    st.messageZh = "未检测到可用的默认麦克风设备";
    return st;
  }
  BOOL muted = FALSE;
  const HRESULT hr = ep->GetMute(&muted);
  if (FAILED(hr)) {
    st.supported = true;
    st.available = false;
    st.state = "unavailable";
    st.errorCode = "MIC_QUERY_FAILED";
    st.systemError = static_cast<uint32_t>(hr);
    st.messageZh = "无法读取麦克风静音状态";
    return st;
  }
  st.supported = true;
  st.available = true;
  st.enabled = (muted != FALSE);
  st.state = (muted != FALSE) ? "on" : "off";
  return st;
}

SystemToggleResult setMicMuteEnabledWin32(bool desiredMuted) {
  SystemToggleResult res{};
  res.target = "micMute";
  auto ep = openDefaultCaptureEndpoint();
  if (!ep) {
    res.ok = false;
    res.errorCode = "HARDWARE_UNAVAILABLE";
    res.messageZh = "未检测到可用的默认麦克风设备";
    res.messageEn = "No default capture audio endpoint available";
    return res;
  }
  const HRESULT hr = ep->SetMute(desiredMuted ? TRUE : FALSE, nullptr);
  if (FAILED(hr)) {
    res.ok = false;
    res.errorCode = "MIC_SET_FAILED";
    res.systemError = static_cast<uint32_t>(hr);
    res.messageZh = "设置麦克风静音状态失败";
    res.messageEn = "IAudioEndpointVolume::SetMute failed";
    return res;
  }
  BOOL actualMuted = FALSE;
  if (SUCCEEDED(ep->GetMute(&actualMuted))) {
    res.currentEnabled = (actualMuted != FALSE);
    res.ok = (*res.currentEnabled == desiredMuted);
  } else {
    res.ok = false;
    res.errorCode = "STATE_VERIFICATION_FAILED";
    res.messageZh = "无法确认麦克风静音状态是否生效";
    res.messageEn = "Failed to verify microphone mute state";
  }
  return res;
}

SystemToggleStatus querySystemToggleWin32(SystemToggleKind kind) {
  switch (kind) {
    case SystemToggleKind::Bluetooth:
#if defined(DOTISLE_HAS_WINRT_RADIOS)
      return queryWinrtRadioStatus(kind, winrt::Windows::Devices::Radios::RadioKind::Bluetooth);
#else
      {
        SystemToggleStatus st{};
        st.kind = kind;
        st.errorCode = "UNSUPPORTED_BUILD";
        st.messageZh = "当前构建未启用 WinRT Radio 接口";
        return st;
      }
#endif
    case SystemToggleKind::Wifi:
#if defined(DOTISLE_HAS_WINRT_RADIOS)
      return queryWinrtRadioStatus(kind, winrt::Windows::Devices::Radios::RadioKind::WiFi);
#else
      {
        SystemToggleStatus st{};
        st.kind = kind;
        st.errorCode = "UNSUPPORTED_BUILD";
        st.messageZh = "当前构建未启用 WinRT Radio 接口";
        return st;
      }
#endif
    case SystemToggleKind::NightLight:
      return queryNightLightStatusWin32();
    case SystemToggleKind::MicMute:
      return queryMicMuteStatusWin32();
    case SystemToggleKind::Count:
      break;
  }
  SystemToggleStatus st{};
  st.kind = kind;
  st.errorCode = "INVALID_TARGET";
  return st;
}

SystemToggleResult setSystemToggleWin32(SystemToggleKind kind, bool desiredEnabled) {
  switch (kind) {
    case SystemToggleKind::Bluetooth:
#if defined(DOTISLE_HAS_WINRT_RADIOS)
      return setWinrtRadioEnabled(kind, winrt::Windows::Devices::Radios::RadioKind::Bluetooth, desiredEnabled);
#else
      {
        SystemToggleResult r{};
        r.ok = false;
        r.target = "bluetooth";
        r.errorCode = "UNSUPPORTED_BUILD";
        r.messageZh = "当前构建未启用 WinRT Radio 接口";
        return r;
      }
#endif
    case SystemToggleKind::Wifi:
#if defined(DOTISLE_HAS_WINRT_RADIOS)
      return setWinrtRadioEnabled(kind, winrt::Windows::Devices::Radios::RadioKind::WiFi, desiredEnabled);
#else
      {
        SystemToggleResult r{};
        r.ok = false;
        r.target = "wifi";
        r.errorCode = "UNSUPPORTED_BUILD";
        r.messageZh = "当前构建未启用 WinRT Radio 接口";
        return r;
      }
#endif
    case SystemToggleKind::NightLight:
      return setNightLightEnabledWin32(desiredEnabled);
    case SystemToggleKind::MicMute:
      return setMicMuteEnabledWin32(desiredEnabled);
    case SystemToggleKind::Count:
      break;
  }
  SystemToggleResult r{};
  r.ok = false;
  r.errorCode = "INVALID_TARGET";
  return r;
}

}  // namespace

UsbActionDispatcher makeWin32UsbDispatcher() {
  UsbBackendAdapter adapter{};
  adapter.getSystemContext = &querySystemDriveContextWin32;
  adapter.enumerateDrives = &enumerateRemovableDrivesWin32;
  adapter.ejectDrive = &ejectRemovableDriveWin32;
  adapter.openInExplorer = &openDriveInExplorerWin32;
  return UsbActionDispatcher(std::move(adapter));
}

SystemToggleDispatcher makeWin32SystemToggleDispatcher() {
  SystemToggleBackendAdapter adapter{};
  adapter.queryStatus = &querySystemToggleWin32;
  adapter.setEnabled = &setSystemToggleWin32;
  return SystemToggleDispatcher(std::move(adapter));
}

namespace {

std::string formatBluetoothMac(const BLUETOOTH_ADDRESS& addr) {
  char buf[16]{};
  std::snprintf(buf, sizeof(buf), "%02X%02X%02X%02X%02X%02X",
                static_cast<unsigned>(addr.rgBytes[5]),
                static_cast<unsigned>(addr.rgBytes[4]),
                static_cast<unsigned>(addr.rgBytes[3]),
                static_cast<unsigned>(addr.rgBytes[2]),
                static_cast<unsigned>(addr.rgBytes[1]),
                static_cast<unsigned>(addr.rgBytes[0]));
  return buf;
}

bool parseBluetoothMac(std::string_view hex, BLUETOOTH_ADDRESS& out) {
  out = BLUETOOTH_ADDRESS{};
  std::string digits;
  digits.reserve(12);
  for (unsigned char c : hex) {
    if (c == ':' || c == '-' || c == ' ') continue;
    if (!std::isxdigit(c)) return false;
    digits.push_back(static_cast<char>(c));
  }
  if (digits.size() != 12) return false;
  for (int i = 0; i < 6; ++i) {
    unsigned val = 0;
    const char hi = digits[static_cast<size_t>(i * 2)];
    const char lo = digits[static_cast<size_t>(i * 2 + 1)];
    auto hexVal = [](char ch) -> unsigned {
      if (ch >= '0' && ch <= '9') return static_cast<unsigned>(ch - '0');
      if (ch >= 'a' && ch <= 'f') return static_cast<unsigned>(ch - 'a' + 10);
      return static_cast<unsigned>(ch - 'A' + 10);
    };
    val = (hexVal(hi) << 4u) | hexVal(lo);
    out.rgBytes[5 - i] = static_cast<BYTE>(val & 0xFFu);
  }
  return true;
}

std::vector<bluetooth_device::BluetoothDeviceInfo> listPairedBluetoothDevicesWin32() {
  std::vector<bluetooth_device::BluetoothDeviceInfo> result;
  BLUETOOTH_DEVICE_SEARCH_PARAMS params{};
  params.dwSize = sizeof(params);
  params.fReturnAuthenticated = TRUE;
  params.fReturnRemembered = TRUE;
  params.fReturnUnknown = FALSE;
  params.fReturnConnected = TRUE;
  params.fIssueInquiry = FALSE;
  params.cTimeoutMultiplier = 0;
  params.hRadio = nullptr;

  BLUETOOTH_DEVICE_INFO bdi{};
  bdi.dwSize = sizeof(bdi);
  HBLUETOOTH_DEVICE_FIND hFind = BluetoothFindFirstDevice(&params, &bdi);
  if (!hFind) return result;

  do {
    bluetooth_device::BluetoothDeviceInfo info{};
    info.address = formatBluetoothMac(bdi.Address);
    info.id = "bt:" + info.address;
    info.name = wideToUtf8(bdi.szName);
    if (info.name.empty()) info.name = info.address;
    info.paired = (bdi.fAuthenticated != FALSE) || (bdi.fRemembered != FALSE);
    info.connected = (bdi.fConnected != FALSE);
    // Bluetooth CoD Major Device Class 0x0400 = Audio/Video
    info.isAudio = ((bdi.ulClassofDevice & 0x1F00u) == 0x0400u);
    info.isBle = false;
    info.batteryPercent = -1;
    result.push_back(std::move(info));
    bdi = BLUETOOTH_DEVICE_INFO{};
    bdi.dwSize = sizeof(bdi);
  } while (BluetoothFindNextDevice(hFind, &bdi));

  BluetoothFindDeviceClose(hFind);
  return result;
}

bluetooth_device::BluetoothDeviceResult setBluetoothDeviceConnectedWin32(
    const bluetooth_device::BluetoothDeviceInfo& device,
    bool connect) {
  bluetooth_device::BluetoothDeviceResult res{};
  res.deviceId = device.id;
  res.deviceName = device.name;
  res.previousConnected = device.connected;
  res.currentConnected = device.connected;

  BLUETOOTH_ADDRESS addr{};
  std::string_view macSrc = !device.address.empty() ? std::string_view(device.address) : std::string_view(device.id);
  if (macSrc.starts_with("bt:") || macSrc.starts_with("BT:")) macSrc.remove_prefix(3);
  if (!parseBluetoothMac(macSrc, addr)) {
    res.ok = false;
    res.errorCode = "INVALID_BLUETOOTH_ADDRESS";
    res.messageZh = "蓝牙设备地址格式无效";
    res.messageEn = "Invalid Bluetooth MAC address";
    return res;
  }

  BLUETOOTH_FIND_RADIO_PARAMS radioParams{};
  radioParams.dwSize = sizeof(radioParams);
  HANDLE rawRadio = nullptr;
  HBLUETOOTH_RADIO_FIND hRadioFind = BluetoothFindFirstRadio(&radioParams, &rawRadio);
  if (!hRadioFind || !rawRadio) {
    if (hRadioFind) BluetoothFindRadioClose(hRadioFind);
    res.ok = false;
    res.systemError = GetLastError();
    res.errorCode = "NO_BLUETOOTH_RADIO";
    res.messageZh = "未检测到可用的本机蓝牙适配器";
    res.messageEn = "No local Bluetooth radio found";
    return res;
  }
  ScopedWinHandle radio(rawRadio);
  BluetoothFindRadioClose(hRadioFind);

  BLUETOOTH_DEVICE_INFO bdi{};
  bdi.dwSize = sizeof(bdi);
  bdi.Address = addr;
  DWORD infoErr = BluetoothGetDeviceInfo(radio.h, &bdi);
  if (infoErr != ERROR_SUCCESS) {
    res.ok = false;
    res.systemError = infoErr;
    res.errorCode = "DEVICE_INFO_FAILED";
    res.messageZh = "无法读取目标蓝牙设备信息";
    res.messageEn = "BluetoothGetDeviceInfo failed";
    return res;
  }

  std::vector<GUID> services(16);
  DWORD svcCount = static_cast<DWORD>(services.size());
  DWORD enumErr = BluetoothEnumerateInstalledServices(radio.h, &bdi, &svcCount, services.data());
  if (enumErr == ERROR_MORE_DATA && svcCount > 0 && svcCount <= 64) {
    services.resize(svcCount);
    enumErr = BluetoothEnumerateInstalledServices(radio.h, &bdi, &svcCount, services.data());
  }
  if (enumErr == ERROR_SUCCESS && svcCount > 0) {
    services.resize(svcCount);
  } else {
    services.clear();
    // 常见蓝牙音频与外设服务 GUID（A2DP Audio Sink / Hands-Free / Headset / HID）
    static constexpr GUID kAudioSink = {0x0000110b, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};
    static constexpr GUID kHandsFree = {0x0000111e, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};
    static constexpr GUID kHeadset   = {0x00001108, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};
    static constexpr GUID kHid       = {0x00001124, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};
    if (device.isAudio) {
      services.push_back(kAudioSink);
      services.push_back(kHandsFree);
      services.push_back(kHeadset);
    } else {
      services.push_back(kHid);
      services.push_back(kAudioSink);
    }
  }

  DWORD lastErr = ERROR_SUCCESS;
  bool anySucceeded = false;
  const DWORD flags = connect ? BLUETOOTH_SERVICE_ENABLE : BLUETOOTH_SERVICE_DISABLE;
  for (const GUID& svc : services) {
    DWORD err = BluetoothSetServiceState(radio.h, &bdi, &svc, flags);
    if (err == ERROR_SUCCESS) {
      anySucceeded = true;
    } else {
      lastErr = err;
    }
  }

  // 重新查询设备真实连接状态，绝不伪造成功
  BLUETOOTH_DEVICE_INFO after{};
  after.dwSize = sizeof(after);
  after.Address = addr;
  if (BluetoothGetDeviceInfo(radio.h, &after) == ERROR_SUCCESS) {
    res.currentConnected = (after.fConnected != FALSE);
  } else {
    res.currentConnected = anySucceeded ? connect : device.connected;
  }

  if (!anySucceeded) {
    res.ok = false;
    res.systemError = lastErr;
    res.errorCode = "BLUETOOTH_SERVICE_STATE_FAILED";
    res.messageZh = connect ? "蓝牙设备连接失败，请确认设备已开机并在附近"
                            : "蓝牙设备断开失败";
    res.messageEn = "BluetoothSetServiceState failed";
    return res;
  }

  res.ok = true;
  res.systemError = 0;
  return res;
}

}  // namespace

bluetooth_device::BluetoothDeviceDispatcher makeWin32BluetoothDeviceDispatcher() {
  bluetooth_device::BluetoothDeviceBackendAdapter adapter{};
  adapter.listPairedDevices = &listPairedBluetoothDevicesWin32;
  adapter.setConnected = &setBluetoothDeviceConnectedWin32;
  return bluetooth_device::BluetoothDeviceDispatcher(std::move(adapter));
}

}  // namespace island::usb_system

#endif  // _WIN32
