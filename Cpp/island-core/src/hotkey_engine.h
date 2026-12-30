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

namespace island::hotkey_engine {

// Platform-independent modifier bitmask matching Win32 RegisterHotKey MOD_* constants.
inline constexpr uint32_t kModAlt = 0x0001u;
inline constexpr uint32_t kModControl = 0x0002u;
inline constexpr uint32_t kModShift = 0x0004u;
inline constexpr uint32_t kModWin = 0x0008u;
inline constexpr uint32_t kModNoRepeat = 0x4000u;

// Win32 ERROR_HOTKEY_ALREADY_REGISTERED (1409)
inline constexpr uint32_t kSysErrHotkeyAlreadyRegistered = 1409u;

inline constexpr std::size_t kMaxHotkeyStringLen = 64;

enum class HotkeyAction : uint8_t {
  ToggleTier = 0,
  ToggleVisibility = 1,
  CycleActivity = 2,
  ExitApp = 3,
  OpenClipboard = 4,
  OpenFileShelf = 5,
  ApproveAiSession = 6,
  RejectAiSession = 7,
  ToggleFocusTimer = 8,
  JoinActiveMeeting = 9,
  ToggleWidgetPeek = 10,
  Count = 11
};

inline constexpr std::size_t kActionCount =
    static_cast<std::size_t>(HotkeyAction::Count);

struct HotkeyActionMeta {
  HotkeyAction action;
  int win32Id;
  std::string_view id;
  std::string_view defaultHotkey;
  std::string_view labelZh;
};

inline constexpr std::array<HotkeyActionMeta, kActionCount> kActionTable = {{
    {HotkeyAction::ToggleTier, 1, "toggleTier", "Ctrl+Alt+F7", "展开/收起灵动岛"},
    {HotkeyAction::ToggleVisibility, 3, "toggleVisibility", "Ctrl+Alt+F9", "显示/隐藏灵动岛"},
    {HotkeyAction::CycleActivity, 4, "cycleActivity", "Ctrl+Alt+F10", "切换灵动岛活动"},
    {HotkeyAction::ExitApp, 5, "exitApp", "Ctrl+Alt+F11", "退出点屿"},
    {HotkeyAction::OpenClipboard, 10, "openClipboard", "", "打开剪贴板历史"},
    {HotkeyAction::OpenFileShelf, 11, "openFileShelf", "", "打开文件暂存架"},
    {HotkeyAction::ApproveAiSession, 12, "approveAiSession", "", "批准 AI 会话请求"},
    {HotkeyAction::RejectAiSession, 13, "rejectAiSession", "", "拒绝 AI 会话请求"},
    {HotkeyAction::ToggleFocusTimer, 14, "toggleFocusTimer", "", "开始/暂停专注计时"},
    {HotkeyAction::JoinActiveMeeting, 15, "joinActiveMeeting", "", "加入当前会议"},
    {HotkeyAction::ToggleWidgetPeek, 16, "toggleWidgetPeek", "Ctrl+Alt+F8", "顶层速览桌面小组件"},
}};

inline const HotkeyActionMeta& actionMeta(HotkeyAction action) noexcept {
  const auto idx = static_cast<std::size_t>(action);
  return kActionTable[idx < kActionCount ? idx : 0];
}

inline std::optional<HotkeyAction> parseActionId(std::string_view id) noexcept {
  for (const auto& meta : kActionTable) {
    if (meta.id == id) return meta.action;
  }
  return std::nullopt;
}

inline std::optional<HotkeyAction> actionFromWin32Id(int win32Id) noexcept {
  for (const auto& meta : kActionTable) {
    if (meta.win32Id == win32Id) return meta.action;
  }
  return std::nullopt;
}

struct ParsedHotkey {
  bool valid = false;
  bool disabled = false;
  uint32_t modifiers = 0;
  uint32_t vk = 0;
  std::string canonical;
  std::string errorCode;
  std::string messageZh;
  std::string messageEn;
};

namespace detail {

inline std::string_view trimAscii(std::string_view s) noexcept {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' ||
                        s.front() == '\r' || s.front() == '\n')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' ||
                        s.back() == '\r' || s.back() == '\n')) {
    s.remove_suffix(1);
  }
  return s;
}

inline std::string toUpperAscii(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s) {
    out.push_back(static_cast<char>(std::toupper(c)));
  }
  return out;
}

struct NamedKey {
  std::string_view token;
  uint32_t vk;
  std::string_view canonical;
};

inline constexpr std::array<NamedKey, 29> kNamedKeys = {{
    {"SPACE", 0x20u, "Space"},
    {"TAB", 0x09u, "Tab"},
    {"ENTER", 0x0Du, "Enter"},
    {"RETURN", 0x0Du, "Enter"},
    {"ESC", 0x1Bu, "Escape"},
    {"ESCAPE", 0x1Bu, "Escape"},
    {"BACKSPACE", 0x08u, "Backspace"},
    {"BS", 0x08u, "Backspace"},
    {"DEL", 0x2Eu, "Delete"},
    {"DELETE", 0x2Eu, "Delete"},
    {"INS", 0x2Du, "Insert"},
    {"INSERT", 0x2Du, "Insert"},
    {"HOME", 0x24u, "Home"},
    {"END", 0x23u, "End"},
    {"PGUP", 0x21u, "PageUp"},
    {"PAGEUP", 0x21u, "PageUp"},
    {"PGDN", 0x22u, "PageDown"},
    {"PAGEDOWN", 0x22u, "PageDown"},
    {"UP", 0x26u, "Up"},
    {"DOWN", 0x28u, "Down"},
    {"LEFT", 0x25u, "Left"},
    {"RIGHT", 0x27u, "Right"},
    {"PAUSE", 0x13u, "Pause"},
    {"PRTSC", 0x2Cu, "PrintScreen"},
    {"PRINTSCREEN", 0x2Cu, "PrintScreen"},
    {"MINUS", 0xBDu, "Minus"},
    {"COMMA", 0xBCu, "Comma"},
    {"PERIOD", 0xBEu, "Period"},
    {"BACKQUOTE", 0xC0u, "Backquote"},
}};

inline bool lookupPrimaryKey(std::string_view upper, uint32_t& outVk,
                             std::string& outCanonical) {
  if (upper.size() == 1) {
    const unsigned char ch = static_cast<unsigned char>(upper[0]);
    if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) {
      outVk = static_cast<uint32_t>(ch);
      outCanonical.assign(1, static_cast<char>(ch));
      return true;
    }
    return false;
  }
  if (upper.size() >= 2 && upper.size() <= 3 && upper[0] == 'F') {
    uint32_t num = 0;
    bool allDigits = true;
    for (std::size_t i = 1; i < upper.size(); ++i) {
      if (upper[i] < '0' || upper[i] > '9') {
        allDigits = false;
        break;
      }
      num = num * 10u + static_cast<uint32_t>(upper[i] - '0');
    }
    if (allDigits && num >= 1u && num <= 24u && upper[1] != '0') {
      outVk = 0x70u + (num - 1u);
      outCanonical = "F" + std::to_string(num);
      return true;
    }
    return false;
  }
  for (const auto& entry : kNamedKeys) {
    if (entry.token == upper) {
      outVk = entry.vk;
      outCanonical.assign(entry.canonical);
      return true;
    }
  }
  return false;
}

}  // namespace detail

inline bool isReservedSystemHotkey(uint32_t modifiers, uint32_t vk) noexcept {
  const uint32_t mods = modifiers & (kModAlt | kModControl | kModShift | kModWin);
  // Ctrl+Alt+Delete
  if (mods == (kModControl | kModAlt) && vk == 0x2Eu) return true;
  // Ctrl+Shift+Escape (Task Manager)
  if (mods == (kModControl | kModShift) && vk == 0x1Bu) return true;
  // Ctrl+Escape (Start menu)
  if (mods == kModControl && vk == 0x1Bu) return true;
  // Alt+Tab, Alt+Shift+Tab, Alt+F4, Alt+Escape
  if (mods == kModAlt && (vk == 0x09u || vk == 0x73u || vk == 0x1Bu)) return true;
  if (mods == (kModAlt | kModShift) && vk == 0x09u) return true;
  // Win+L, Win+D, Win+E, Win+R, Win+Tab, Win+X, Win+G, Win+V, Win+Space, Win+PrintScreen
  if (mods == kModWin &&
      (vk == 'L' || vk == 'D' || vk == 'E' || vk == 'R' || vk == 'X' ||
       vk == 'G' || vk == 'V' || vk == 0x09u || vk == 0x20u || vk == 0x2Cu)) {
    return true;
  }
  return false;
}

inline ParsedHotkey parseHotkey(std::string_view raw) {
  ParsedHotkey out{};
  if (raw.size() > kMaxHotkeyStringLen) {
    out.errorCode = "HOTKEY_TOO_LONG";
    out.messageZh = "热键字符串过长";
    out.messageEn = "Hotkey string exceeds maximum length";
    return out;
  }
  for (unsigned char c : raw) {
    if ((c < 0x20u && c != '\t') || c >= 0x7Fu) {
      out.errorCode = "INVALID_CHARACTER";
      out.messageZh = "热键包含非法控制字符或非 ASCII 字符";
      out.messageEn = "Hotkey contains invalid control or non-ASCII characters";
      return out;
    }
  }

  const std::string_view trimmed = detail::trimAscii(raw);
  if (trimmed.empty()) {
    out.valid = true;
    out.disabled = true;
    return out;
  }

  uint32_t mods = 0;
  uint32_t vk = 0;
  std::string keyCanonical;

  std::size_t pos = 0;
  while (true) {
    const std::size_t plus = trimmed.find('+', pos);
    const std::string_view seg = detail::trimAscii(
        plus == std::string_view::npos ? trimmed.substr(pos)
                                       : trimmed.substr(pos, plus - pos));
    if (seg.empty()) {
      out.errorCode = "EMPTY_TOKEN";
      out.messageZh = "热键格式无效，包含空按键段";
      out.messageEn = "Hotkey format invalid: empty token around '+'";
      return out;
    }

    const std::string upper = detail::toUpperAscii(seg);
    uint32_t bit = 0;
    if (upper == "CTRL" || upper == "CONTROL") {
      bit = kModControl;
    } else if (upper == "ALT") {
      bit = kModAlt;
    } else if (upper == "SHIFT") {
      bit = kModShift;
    } else if (upper == "WIN" || upper == "WINDOWS" || upper == "SUPER" ||
               upper == "META") {
      bit = kModWin;
    }

    if (bit != 0) {
      if ((mods & bit) != 0) {
        out.errorCode = "DUPLICATE_MODIFIER";
        out.messageZh = "热键包含重复修饰键";
        out.messageEn = "Hotkey contains duplicate modifier key";
        return out;
      }
      mods |= bit;
    } else {
      if (vk != 0) {
        out.errorCode = "MULTIPLE_PRIMARY_KEYS";
        out.messageZh = "热键只能包含一个主键";
        out.messageEn = "Hotkey must contain exactly one primary key";
        return out;
      }
      if (!detail::lookupPrimaryKey(upper, vk, keyCanonical)) {
        out.errorCode = "UNKNOWN_KEY";
        out.messageZh = "不支持的按键名称：" + std::string(seg);
        out.messageEn = "Unsupported key token: " + std::string(seg);
        return out;
      }
    }

    if (plus == std::string_view::npos) break;
    pos = plus + 1;
  }

  if (mods == 0) {
    out.errorCode = "MISSING_MODIFIER";
    out.messageZh = "全局热键必须包含至少一个修饰键（Ctrl/Alt/Shift/Win）";
    out.messageEn = "Global hotkey requires at least one modifier key";
    return out;
  }
  if (vk == 0) {
    out.errorCode = "MISSING_PRIMARY_KEY";
    out.messageZh = "全局热键缺少主键";
    out.messageEn = "Global hotkey is missing a primary key";
    return out;
  }
  if (isReservedSystemHotkey(mods, vk)) {
    out.errorCode = "RESERVED_SHORTCUT";
    out.messageZh = "该快捷键为系统保留快捷键，禁止绑定";
    out.messageEn = "Shortcut is reserved by the operating system";
    return out;
  }

  std::string canonical;
  if ((mods & kModControl) != 0) canonical += "Ctrl+";
  if ((mods & kModAlt) != 0) canonical += "Alt+";
  if ((mods & kModShift) != 0) canonical += "Shift+";
  if ((mods & kModWin) != 0) canonical += "Win+";
  canonical += keyCanonical;

  out.valid = true;
  out.disabled = false;
  out.modifiers = mods;
  out.vk = vk;
  out.canonical = std::move(canonical);
  return out;
}

struct HotkeyConfigMap {
  std::array<std::string, kActionCount> bindings;

  static HotkeyConfigMap defaults() {
    HotkeyConfigMap cfg;
    for (std::size_t i = 0; i < kActionCount; ++i) {
      cfg.bindings[i] = std::string(kActionTable[i].defaultHotkey);
    }
    return cfg;
  }

  const std::string& get(HotkeyAction action) const noexcept {
    return bindings[static_cast<std::size_t>(action)];
  }

  void set(HotkeyAction action, std::string value) {
    bindings[static_cast<std::size_t>(action)] = std::move(value);
  }

  bool operator==(const HotkeyConfigMap& other) const noexcept = default;
};

struct ValidationResult {
  bool ok = false;
  std::string errorCode;
  std::string actionId;
  std::string conflictActionId;
  std::string messageZh;
  std::string messageEn;
  HotkeyConfigMap canonicalConfig;
  std::array<ParsedHotkey, kActionCount> parsed{};
};

inline ValidationResult validateBindings(
    const HotkeyConfigMap& input,
    std::string_view externalQuickHotkey = {}) {
  ValidationResult res{};
  res.canonicalConfig = input;

  ParsedHotkey externalParsed{};
  bool hasExternal = false;
  if (!detail::trimAscii(externalQuickHotkey).empty()) {
    externalParsed = parseHotkey(externalQuickHotkey);
    hasExternal = externalParsed.valid && !externalParsed.disabled;
  }

  for (std::size_t i = 0; i < kActionCount; ++i) {
    const auto& meta = kActionTable[i];
    auto p = parseHotkey(input.bindings[i]);
    if (!p.valid) {
      res.ok = false;
      res.errorCode = p.errorCode;
      res.actionId = std::string(meta.id);
      res.messageZh = std::string(meta.labelZh) + "：" + p.messageZh;
      res.messageEn = std::string(meta.id) + ": " + p.messageEn;
      return res;
    }
    res.parsed[i] = p;
    res.canonicalConfig.bindings[i] = p.disabled ? "" : p.canonical;
  }

  // Internal duplicate check
  for (std::size_t i = 0; i < kActionCount; ++i) {
    if (res.parsed[i].disabled) continue;
    for (std::size_t j = i + 1; j < kActionCount; ++j) {
      if (res.parsed[j].disabled) continue;
      if (res.parsed[i].modifiers == res.parsed[j].modifiers &&
          res.parsed[i].vk == res.parsed[j].vk) {
        res.ok = false;
        res.errorCode = "DUPLICATE_HOTKEY";
        res.actionId = std::string(kActionTable[j].id);
        res.conflictActionId = std::string(kActionTable[i].id);
        res.messageZh = "热键 " + res.parsed[j].canonical + " 与“" +
                        std::string(kActionTable[i].labelZh) + "”冲突";
        res.messageEn = "Hotkey " + res.parsed[j].canonical +
                        " conflicts with " + std::string(kActionTable[i].id);
        return res;
      }
    }
    if (hasExternal && res.parsed[i].modifiers == externalParsed.modifiers &&
        res.parsed[i].vk == externalParsed.vk) {
      res.ok = false;
      res.errorCode = "CONFLICTS_WITH_QUICK_HOTKEY";
      res.actionId = std::string(kActionTable[i].id);
      res.conflictActionId = "QuickReminderHotkey";
      res.messageZh = "热键 " + res.parsed[i].canonical + " 与快速提醒快捷键冲突";
      res.messageEn = "Hotkey " + res.parsed[i].canonical +
                      " conflicts with QuickReminderHotkey";
      return res;
    }
  }

  res.ok = true;
  return res;
}

inline backup::JsonValue toJsonValue(const HotkeyConfigMap& cfg) {
  backup::JsonValue::Object obj;
  for (std::size_t i = 0; i < kActionCount; ++i) {
    obj[std::string(kActionTable[i].id)] = backup::JsonValue(cfg.bindings[i]);
  }
  return backup::JsonValue(std::move(obj));
}

inline std::string serializeHotkeyConfigJson(const HotkeyConfigMap& cfg) {
  return backup::serializeCanonicalJson(toJsonValue(cfg));
}

inline bool parseHotkeyConfigJson(std::string_view jsonText,
                                  HotkeyConfigMap& out,
                                  std::string* outErrorCode = nullptr,
                                  std::string* outMessageZh = nullptr,
                                  bool strictKeys = true) {
  backup::JsonValue parsed;
  std::string parseErr;
  if (!backup::parseJsonStrict(jsonText, parsed, &parseErr) ||
      !parsed.isObject()) {
    if (outErrorCode) *outErrorCode = "INVALID_JSON";
    if (outMessageZh) *outMessageZh = "热键配置 JSON 格式无效";
    return false;
  }

  HotkeyConfigMap next = HotkeyConfigMap::defaults();
  for (const auto& [k, v] : parsed.asObject()) {
    auto act = parseActionId(k);
    if (!act) {
      if (strictKeys) {
        if (outErrorCode) *outErrorCode = "UNKNOWN_ACTION";
        if (outMessageZh) *outMessageZh = "未知的热键动作 ID：" + k;
        return false;
      }
      continue;
    }
    if (!v.isString()) {
      if (outErrorCode) *outErrorCode = "INVALID_FIELD_TYPE";
      if (outMessageZh) *outMessageZh = "热键字段 " + k + " 必须为字符串";
      return false;
    }
    next.set(*act, v.asString());
  }

  auto validation = validateBindings(next);
  if (!validation.ok) {
    if (outErrorCode) *outErrorCode = validation.errorCode;
    if (outMessageZh) *outMessageZh = validation.messageZh;
    return false;
  }
  out = std::move(validation.canonicalConfig);
  return true;
}

enum class RegistrationStatus : uint8_t {
  Registered = 0,
  Disabled = 1,
  Conflict = 2,
  Failed = 3,
  Invalid = 4
};

inline std::string_view registrationStatusString(RegistrationStatus s) noexcept {
  switch (s) {
    case RegistrationStatus::Registered: return "registered";
    case RegistrationStatus::Disabled: return "disabled";
    case RegistrationStatus::Conflict: return "conflict";
    case RegistrationStatus::Failed: return "failed";
    case RegistrationStatus::Invalid: return "invalid";
  }
  return "failed";
}

inline std::string formatCanonicalHotkey(uint32_t modifiers, uint32_t vk) {
  std::string keyName;
  if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
    keyName.assign(1, static_cast<char>(vk));
  } else if (vk >= 0x70u && vk <= 0x87u) {
    keyName = "F" + std::to_string(vk - 0x70u + 1u);
  } else {
    for (const auto& entry : detail::kNamedKeys) {
      if (entry.vk == vk) {
        keyName.assign(entry.canonical);
        break;
      }
    }
  }
  if (keyName.empty()) return {};
  std::string canonical;
  if ((modifiers & kModControl) != 0) canonical += "Ctrl+";
  if ((modifiers & kModAlt) != 0) canonical += "Alt+";
  if ((modifiers & kModShift) != 0) canonical += "Shift+";
  if ((modifiers & kModWin) != 0) canonical += "Win+";
  canonical += keyName;
  return canonical;
}

inline std::string suggestAlternativeHotkey(
    uint32_t conflictMods,
    uint32_t conflictVk,
    const std::vector<std::pair<uint32_t, uint32_t>>& occupiedCombos) {
  const uint32_t cleanConflictMods =
      conflictMods & (kModAlt | kModControl | kModShift | kModWin);
  auto isUsed = [&](uint32_t m, uint32_t v) -> bool {
    if (m == cleanConflictMods && v == conflictVk) return true;
    for (const auto& [om, ov] : occupiedCombos) {
      if ((om & (kModAlt | kModControl | kModShift | kModWin)) == m && ov == v) {
        return true;
      }
    }
    return false;
  };

  static constexpr std::array<uint32_t, 5> kModCandidates = {
      kModControl | kModAlt | kModShift,
      kModControl | kModShift,
      kModAlt | kModShift,
      kModControl | kModWin,
      kModControl | kModAlt,
  };

  // 1. Prefer same primary key with an alternate modifier combination.
  if (conflictVk != 0) {
    for (uint32_t m : kModCandidates) {
      if (isReservedSystemHotkey(m, conflictVk) || isUsed(m, conflictVk)) continue;
      std::string formatted = formatCanonicalHotkey(m, conflictVk);
      if (!formatted.empty()) return formatted;
    }
  }

  // 2. Fallback to safe function keys F6..F12 with Ctrl+Alt+Shift or Ctrl+Alt.
  static constexpr std::array<uint32_t, 7> kFallbackVks = {
      0x75u, 0x76u, 0x77u, 0x78u, 0x79u, 0x7Au, 0x7Bu,
  };
  for (uint32_t m : {kModControl | kModAlt | kModShift, kModControl | kModAlt}) {
    for (uint32_t vk : kFallbackVks) {
      if (isReservedSystemHotkey(m, vk) || isUsed(m, vk)) continue;
      std::string formatted = formatCanonicalHotkey(m, vk);
      if (!formatted.empty()) return formatted;
    }
  }
  return {};
}

struct HotkeyRegistrationEntry {
  HotkeyAction action = HotkeyAction::ToggleTier;
  int win32Id = 0;
  std::string actionId;
  std::string canonicalHotkey;
  RegistrationStatus status = RegistrationStatus::Disabled;
  uint32_t systemError = 0;
  std::string conflictHotkeyId;
  std::string suggestedHotkey;
  std::string messageZh;
};

struct HotkeyRegistrationReport {
  uint64_t revision = 0;
  bool allSucceeded = true;
  std::size_t registeredCount = 0;
  std::size_t disabledCount = 0;
  std::size_t failedCount = 0;
  std::string errorCode;
  std::string conflictHotkeyId;
  std::string suggestedHotkey;
  std::string messageZh;
  std::array<HotkeyRegistrationEntry, kActionCount> entries{};
};

inline backup::JsonValue reportToJsonValue(const HotkeyRegistrationReport& r) {
  backup::JsonValue::Object root;
  root["revision"] = backup::JsonValue(static_cast<double>(r.revision));
  root["allSucceeded"] = backup::JsonValue(r.allSucceeded);
  root["registeredCount"] = backup::JsonValue(static_cast<double>(r.registeredCount));
  root["disabledCount"] = backup::JsonValue(static_cast<double>(r.disabledCount));
  root["failedCount"] = backup::JsonValue(static_cast<double>(r.failedCount));
  if (!r.errorCode.empty()) root["errorCode"] = backup::JsonValue(r.errorCode);
  if (!r.conflictHotkeyId.empty()) {
    root["conflictHotkeyId"] = backup::JsonValue(r.conflictHotkeyId);
  }
  if (!r.suggestedHotkey.empty()) {
    root["suggestedHotkey"] = backup::JsonValue(r.suggestedHotkey);
  }
  if (!r.messageZh.empty()) root["message"] = backup::JsonValue(r.messageZh);

  backup::JsonValue::Array arr;
  arr.reserve(kActionCount);
  for (const auto& e : r.entries) {
    backup::JsonValue::Object eo;
    eo["actionId"] = backup::JsonValue(e.actionId);
    eo["win32Id"] = backup::JsonValue(static_cast<double>(e.win32Id));
    eo["hotkey"] = backup::JsonValue(e.canonicalHotkey);
    eo["status"] = backup::JsonValue(std::string(registrationStatusString(e.status)));
    eo["systemError"] = backup::JsonValue(static_cast<double>(e.systemError));
    eo["conflictHotkeyId"] = backup::JsonValue(e.conflictHotkeyId);
    if (!e.suggestedHotkey.empty()) {
      eo["suggestedHotkey"] = backup::JsonValue(e.suggestedHotkey);
    }
    eo["message"] = backup::JsonValue(e.messageZh);
    arr.emplace_back(std::move(eo));
  }
  root["entries"] = backup::JsonValue(std::move(arr));
  return backup::JsonValue(std::move(root));
}

inline std::string serializeRegistrationReportJson(
    const HotkeyRegistrationReport& r) {
  return backup::serializeCanonicalJson(reportToJsonValue(r));
}

// Pure C++23 runtime manager with injectable OS RegisterHotKey / UnregisterHotKey adapters.
class HotkeyRuntimeManager {
 public:
  using RegisterFn =
      std::function<bool(int win32Id, uint32_t modifiers, uint32_t vk, uint32_t& outSysErr)>;
  using UnregisterFn = std::function<bool(int win32Id)>;

  HotkeyRuntimeManager(RegisterFn regFn, UnregisterFn unregFn)
      : registerFn_(std::move(regFn)), unregisterFn_(std::move(unregFn)) {
    initEmptyEntries(report_);
  }

  HotkeyRegistrationReport applyConfig(const HotkeyConfigMap& next,
                                       std::string_view externalQuickHotkey = {},
                                       bool rollbackOnFailure = false) {
    auto validation = validateBindings(next, externalQuickHotkey);
    if (!validation.ok) {
      HotkeyRegistrationReport fail = report_;
      fail.revision = ++revision_;
      fail.allSucceeded = false;
      fail.errorCode = validation.errorCode;
      fail.conflictHotkeyId = validation.conflictActionId;
      fail.messageZh = validation.messageZh;
      if (auto act = parseActionId(validation.actionId)) {
        auto& e = fail.entries[static_cast<std::size_t>(*act)];
        e.status = (validation.errorCode == "DUPLICATE_HOTKEY" ||
                    validation.errorCode == "CONFLICTS_WITH_QUICK_HOTKEY")
                       ? RegistrationStatus::Conflict
                       : RegistrationStatus::Invalid;
        e.conflictHotkeyId = validation.conflictActionId;
        e.messageZh = validation.messageZh;
      }
      return fail;
    }

    const auto prevActive = activeBindings_;
    const auto prevConfig = activeConfig_;
    const auto prevReport = report_;

    // Unregister any currently active hotkeys before applying the new set so
    // swapping two hotkeys (e.g. swapping F7 <-> F9) never self-conflicts in OS.
    unregisterActiveOnly();

    HotkeyRegistrationReport nextReport{};
    nextReport.revision = ++revision_;
    initEmptyEntries(nextReport);

    std::array<std::optional<ParsedHotkey>, kActionCount> newlyActive{};
    std::vector<std::pair<uint32_t, uint32_t>> occupiedCombos;
    occupiedCombos.reserve(kActionCount + 1);
    for (std::size_t idx = 0; idx < kActionCount; ++idx) {
      if (!validation.parsed[idx].disabled) {
        occupiedCombos.emplace_back(validation.parsed[idx].modifiers, validation.parsed[idx].vk);
      }
    }
    if (!detail::trimAscii(externalQuickHotkey).empty()) {
      auto extP = parseHotkey(externalQuickHotkey);
      if (extP.valid && !extP.disabled) {
        occupiedCombos.emplace_back(extP.modifiers, extP.vk);
      }
    }

    bool anyFailure = false;
    std::string firstErrCode;
    std::string firstConflictId;
    std::string firstSuggestedHotkey;
    std::string firstMessageZh;

    for (std::size_t i = 0; i < kActionCount; ++i) {
      const auto& meta = kActionTable[i];
      const auto& p = validation.parsed[i];
      auto& entry = nextReport.entries[i];
      entry.action = meta.action;
      entry.win32Id = meta.win32Id;
      entry.actionId = std::string(meta.id);
      entry.canonicalHotkey = p.disabled ? "" : p.canonical;

      if (p.disabled) {
        entry.status = RegistrationStatus::Disabled;
        entry.messageZh = "已禁用";
        ++nextReport.disabledCount;
        continue;
      }

      uint32_t sysErr = 0;
      const bool ok = registerFn_ &&
                      registerFn_(meta.win32Id, p.modifiers | kModNoRepeat, p.vk, sysErr);
      if (ok) {
        entry.status = RegistrationStatus::Registered;
        entry.systemError = 0;
        entry.messageZh = "已注册";
        newlyActive[i] = p;
        ++nextReport.registeredCount;
      } else {
        anyFailure = true;
        ++nextReport.failedCount;
        entry.systemError = sysErr;
        if (sysErr == kSysErrHotkeyAlreadyRegistered) {
          entry.status = RegistrationStatus::Conflict;
          entry.conflictHotkeyId = std::string(meta.id);
          entry.suggestedHotkey =
              suggestAlternativeHotkey(p.modifiers, p.vk, occupiedCombos);
          if (!entry.suggestedHotkey.empty()) {
            auto sugParsed = parseHotkey(entry.suggestedHotkey);
            if (sugParsed.valid && !sugParsed.disabled) {
              occupiedCombos.emplace_back(sugParsed.modifiers, sugParsed.vk);
            }
          }
          entry.messageZh = "热键 " + p.canonical + " 已被其他程序占用（错误码 1409）";
          if (!entry.suggestedHotkey.empty()) {
            entry.messageZh += "，建议改用 " + entry.suggestedHotkey;
          }
          if (firstErrCode.empty()) {
            firstErrCode = "OS_HOTKEY_CONFLICT";
            firstConflictId = entry.conflictHotkeyId;
            firstSuggestedHotkey = entry.suggestedHotkey;
            firstMessageZh = entry.messageZh;
          }
        } else {
          entry.status = RegistrationStatus::Failed;
          entry.conflictHotkeyId = std::string(meta.id);
          entry.messageZh = "热键 " + p.canonical + " 注册失败（错误码 " +
                            std::to_string(sysErr) + "）";
          if (firstErrCode.empty()) {
            firstErrCode = "OS_REGISTER_FAILED";
            firstConflictId = entry.conflictHotkeyId;
            firstMessageZh = entry.messageZh;
          }
        }
      }
    }

    if (anyFailure && rollbackOnFailure) {
      // Unregister partially registered new bindings and restore previous bindings.
      for (std::size_t i = 0; i < kActionCount; ++i) {
        if (newlyActive[i].has_value() && unregisterFn_) {
          unregisterFn_(kActionTable[i].win32Id);
        }
      }
      activeBindings_.fill(std::nullopt);
      HotkeyRegistrationReport restored = prevReport;
      restored.revision = nextReport.revision;
      bool restoreFailed = false;
      for (std::size_t i = 0; i < kActionCount; ++i) {
        if (!prevActive[i].has_value()) continue;
        uint32_t restoreErr = 0;
        const bool restoredOk =
            registerFn_ &&
            registerFn_(kActionTable[i].win32Id,
                        prevActive[i]->modifiers | kModNoRepeat,
                        prevActive[i]->vk, restoreErr);
        if (restoredOk) {
          activeBindings_[i] = prevActive[i];
          continue;
        }
        restoreFailed = true;
        auto& entry = restored.entries[i];
        entry.action = kActionTable[i].action;
        entry.win32Id = kActionTable[i].win32Id;
        entry.actionId = std::string(kActionTable[i].id);
        entry.canonicalHotkey = prevActive[i]->canonical;
        entry.systemError = restoreErr;
        entry.conflictHotkeyId = std::string(kActionTable[i].id);
        if (restoreErr == kSysErrHotkeyAlreadyRegistered) {
          entry.status = RegistrationStatus::Conflict;
          entry.messageZh = "回滚时热键 " + prevActive[i]->canonical +
                            " 恢复失败：已被其他程序占用（错误码 1409）";
        } else {
          entry.status = RegistrationStatus::Failed;
          entry.messageZh = "回滚时热键 " + prevActive[i]->canonical +
                            " 恢复失败（错误码 " + std::to_string(restoreErr) + "）";
        }
      }
      activeConfig_ = prevConfig;
      if (restoreFailed) {
        restored.allSucceeded = false;
        restored.registeredCount = 0;
        restored.disabledCount = 0;
        restored.failedCount = 0;
        restored.errorCode = "HOTKEY_ROLLBACK_RESTORE_FAILED";
        restored.conflictHotkeyId.clear();
        restored.messageZh = "热键更新失败且回滚未能完整恢复先前注册状态";
        for (std::size_t i = 0; i < kActionCount; ++i) {
          const auto status = restored.entries[i].status;
          if (status == RegistrationStatus::Registered) {
            ++restored.registeredCount;
          } else if (status == RegistrationStatus::Disabled) {
            ++restored.disabledCount;
          } else if (status == RegistrationStatus::Conflict ||
                     status == RegistrationStatus::Failed ||
                     status == RegistrationStatus::Invalid) {
            ++restored.failedCount;
            if (restored.conflictHotkeyId.empty()) {
              restored.conflictHotkeyId = restored.entries[i].actionId;
            }
          }
        }
        report_ = restored;
      } else {
        report_ = prevReport;
        report_.revision = nextReport.revision;
      }
      nextReport.allSucceeded = false;
      nextReport.errorCode = firstErrCode;
      nextReport.conflictHotkeyId = firstConflictId;
      nextReport.suggestedHotkey = firstSuggestedHotkey;
      nextReport.messageZh = firstMessageZh;
      return nextReport;
    }

    activeBindings_ = newlyActive;
    activeConfig_ = validation.canonicalConfig;
    nextReport.allSucceeded = !anyFailure;
    nextReport.errorCode = firstErrCode;
    nextReport.conflictHotkeyId = firstConflictId;
    nextReport.suggestedHotkey = firstSuggestedHotkey;
    nextReport.messageZh = firstMessageZh;
    report_ = nextReport;
    return nextReport;
  }

  void unregisterAll() {
    unregisterActiveOnly();
    report_.revision = ++revision_;
    report_.allSucceeded = true;
    report_.registeredCount = 0;
    report_.disabledCount = kActionCount;
    report_.failedCount = 0;
    report_.errorCode.clear();
    report_.conflictHotkeyId.clear();
    report_.messageZh.clear();
    initEmptyEntries(report_);
  }

  const HotkeyRegistrationReport& report() const noexcept { return report_; }
  const HotkeyConfigMap& activeConfig() const noexcept { return activeConfig_; }

  bool isRegistered(HotkeyAction action) const noexcept {
    return activeBindings_[static_cast<std::size_t>(action)].has_value();
  }

 private:
  static void initEmptyEntries(HotkeyRegistrationReport& r) {
    for (std::size_t i = 0; i < kActionCount; ++i) {
      r.entries[i].action = kActionTable[i].action;
      r.entries[i].win32Id = kActionTable[i].win32Id;
      r.entries[i].actionId = std::string(kActionTable[i].id);
      r.entries[i].canonicalHotkey.clear();
      r.entries[i].status = RegistrationStatus::Disabled;
      r.entries[i].systemError = 0;
      r.entries[i].conflictHotkeyId.clear();
      r.entries[i].suggestedHotkey.clear();
      r.entries[i].messageZh = "未注册";
    }
  }

  void unregisterActiveOnly() {
    for (std::size_t i = 0; i < kActionCount; ++i) {
      if (activeBindings_[i].has_value()) {
        if (unregisterFn_) unregisterFn_(kActionTable[i].win32Id);
        activeBindings_[i].reset();
      }
    }
  }

  RegisterFn registerFn_;
  UnregisterFn unregisterFn_;
  HotkeyConfigMap activeConfig_ = HotkeyConfigMap::defaults();
  std::array<std::optional<ParsedHotkey>, kActionCount> activeBindings_{};
  HotkeyRegistrationReport report_{};
  uint64_t revision_ = 0;
};

}  // namespace island::hotkey_engine
