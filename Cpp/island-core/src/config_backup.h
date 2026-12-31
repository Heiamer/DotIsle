#pragma once

#include "dotisle_version.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace island::backup {

inline constexpr int kBackupSchemaVersion = 1;
inline constexpr int kMigrationJournalVersion = 1;
inline constexpr std::string_view kBackupAppVersion = DOTISLE_VERSION_STR;
inline constexpr std::size_t kMaxBackupBytes = 16u * 1024u * 1024u;
inline constexpr std::size_t kMaxSingleClipboardImageBytes = 2u * 1024u * 1024u;
inline constexpr std::size_t kMaxTotalClipboardImagesBytes = 6u * 1024u * 1024u;
inline constexpr std::size_t kMaxClipboardImagesCount = 64u;
inline constexpr std::string_view kMigrationJournalFileName =
    ".dotisle-migration-journal.json";
inline constexpr std::string_view kMigrationStagingDirName =
    ".dotisle-migration-staging";
inline constexpr std::string_view kMigrationBackupDirName =
    ".dotisle-migration-backup";

// 白名单子系统数据文件（随全量配置迁移打包导出、两阶段事务原子还原与损坏回滚）：
// 严禁包含任何 DPAPI 凭据文件（*.dpapi）、日志、缓存或第三方凭证。
inline constexpr std::string_view kAllowedSubsystemDataFiles[] = {
    "todos.json",
    "timers.json",
    "workflows.json",
    "focus-stats.json",
    "screen-time.json",
    "rules.json",
    "usage.json",
    "extensions-v1.json",
    "history.json",
    "notification_inbox.json",
    "WidgetStudio/drafts.json",
};

bool isAllowedSubsystemDataFile(std::string_view name);

struct JsonValue {
  using Object = std::map<std::string, JsonValue>;
  using Array = std::vector<JsonValue>;
  using Storage =
      std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;

  Storage data{nullptr};

  JsonValue() = default;
  JsonValue(std::nullptr_t) : data(nullptr) {}
  JsonValue(bool value) : data(value) {}
  JsonValue(double value) : data(value) {}
  JsonValue(int value) : data(static_cast<double>(value)) {}
  JsonValue(std::string value) : data(std::move(value)) {}
  JsonValue(const char *value) : data(std::string(value ? value : "")) {}
  JsonValue(Array value) : data(std::move(value)) {}
  JsonValue(Object value) : data(std::move(value)) {}

  bool isNull() const { return std::holds_alternative<std::nullptr_t>(data); }
  bool isBool() const { return std::holds_alternative<bool>(data); }
  bool isNumber() const { return std::holds_alternative<double>(data); }
  bool isString() const { return std::holds_alternative<std::string>(data); }
  bool isArray() const { return std::holds_alternative<Array>(data); }
  bool isObject() const { return std::holds_alternative<Object>(data); }

  bool asBool(bool fallback = false) const {
    return isBool() ? std::get<bool>(data) : fallback;
  }
  double asNumber(double fallback = 0.0) const {
    return isNumber() ? std::get<double>(data) : fallback;
  }
  const std::string &asString() const { return std::get<std::string>(data); }
  const Array &asArray() const { return std::get<Array>(data); }
  Array &asArray() { return std::get<Array>(data); }
  const Object &asObject() const { return std::get<Object>(data); }
  Object &asObject() { return std::get<Object>(data); }
};

struct BackupError {
  std::string code;
  std::string messageZh;
  std::string messageEn;

  bool ok() const { return code.empty(); }
};

struct ExportOptions {
  bool includeClipboard = false;
  bool includeClipboardImages = false;
  std::size_t maxSingleImageBytes = kMaxSingleClipboardImageBytes;
  std::size_t maxTotalImageBytes = kMaxTotalClipboardImagesBytes;
};

// Pure C++23 export option resolver shared by model.cpp and settings.cpp:
// - includeClipboard defaults to false;
// - includeClipboardImages defaults to includeClipboard when omitted, and is
//   always forced false when includeClipboard is false.
inline ExportOptions resolveExportOptions(
    std::optional<bool> includeClipboard = std::nullopt,
    std::optional<bool> includeClipboardImages = std::nullopt) noexcept {
  ExportOptions opts;
  opts.includeClipboard = includeClipboard.value_or(false);
  opts.includeClipboardImages =
      opts.includeClipboard && includeClipboardImages.value_or(true);
  return opts;
}

struct StrippedCategorySummary {
  std::string category;
  std::string labelZh;
  std::size_t count = 0;
};

struct CredentialHint {
  std::string id;
  std::string titleZh;
  std::string locationZh;
  std::string reasonZh;
};

struct RecoveryResult {
  bool recovered = false;
  bool hadPendingTransaction = false;
  std::vector<std::string> restoredFiles;
  std::vector<std::string> removedPartialFiles;
  std::string messageZh;
  std::string messageEn;
  BackupError error;
};

struct BackupBundle {
  int schemaVersion = kBackupSchemaVersion;
  std::string appVersion = std::string(kBackupAppVersion);
  std::string exportedAt;
  std::string checksum;
  JsonValue settings;
  std::optional<JsonValue> preferences;
  std::optional<JsonValue> clipboard;
  std::optional<JsonValue> dataFiles;
  std::vector<StrippedCategorySummary> strippedCategories;
  std::vector<CredentialHint> reenterCredentials;
};

struct ExportResult {
  bool success = false;
  BackupError error;
  BackupBundle bundle;
  std::string json;
  std::filesystem::path outputPath;
  std::size_t strippedSensitiveCount = 0;
  std::vector<std::string> strippedKeys;
  std::vector<StrippedCategorySummary> strippedCategories;
  std::vector<CredentialHint> reenterCredentials;
  std::size_t clipboardEntryCount = 0;
  std::size_t clipboardImageCount = 0;
  std::size_t skippedImageCount = 0;
  std::size_t dataFileCount = 0;
};

struct ImportResult {
  bool success = false;
  BackupError error;
  int schemaVersion = 0;
  std::string appVersion;
  std::string exportedAt;
  std::string checksum;
  std::string language;
  std::filesystem::path rollbackPath;
  std::size_t strippedSensitiveCount = 0;
  JsonValue normalizedSettings;
  std::optional<JsonValue> preferences;
  std::size_t clipboardRestoredCount = 0;
  std::size_t clipboardImageRestoredCount = 0;
  std::size_t dataFilesRestoredCount = 0;
  std::vector<CredentialHint> reenterCredentials;
  bool transactionRolledBack = false;
};

struct ResetResult {
  bool success = false;
  BackupError error;
  std::filesystem::path rollbackPath;
  std::string language = "zh-CN";
  JsonValue defaultSettings;
};

// Strips UTF-8 BOM (EF BB BF) if present.
std::string_view stripUtf8Bom(std::string_view input);

// Strict RFC-8259 JSON parser (handles UTF-8 BOM, rejects trailing
// garbage/truncation).
bool parseJsonStrict(std::string_view input, JsonValue &out,
                     std::string *errorOut = nullptr);

// Canonical compact JSON serializer (lexicographically sorted object keys,
// deterministic numbers).
std::string serializeCanonicalJson(const JsonValue &value);

// Pretty-printed UTF-8 JSON serializer (2-space indent, LF newlines).
std::string serializePrettyJson(const JsonValue &value);

// Lowercase 64-char SHA-256 hex digest.
std::string sha256Hex(std::string_view data);

// RFC 4648 Base64 encode/decode helpers.
std::string base64Encode(std::string_view raw);
bool base64DecodeStrict(std::string_view encoded, std::string &out);

// Real current UTC ISO-8601 timestamp (YYYY-MM-DDTHH:MM:SSZ).
std::string currentUtcIso8601();

// Default dated backup filename (e.g. dotisle-backup-YYYYMMDD.json).
std::string defaultBackupFilename();

// Returns true if a JSON object key or string value looks like a sensitive
// credential, DPAPI blob, third-party raw config, or local log/cache path.
bool isSensitiveKeyName(std::string_view key);
bool isSensitiveValueString(std::string_view value);

// Recursively strips sensitive keys, DPAPI/token values, third-party raw
// configs, and local log/cache paths from a JSON value in-place (with
// allowlist enforcement for structured account/source arrays).
std::size_t
stripSensitiveFields(JsonValue &value,
                     std::vector<std::string> *strippedKeys = nullptr,
                     std::string_view prefix = "");

// Classifies stripped key paths into human-readable categories.
std::vector<StrippedCategorySummary>
summarizeStrippedCategories(const std::vector<std::string> &strippedKeys);

// Builds the list of credentials that should be re-entered on the target PC.
std::vector<CredentialHint>
buildReenterCredentialHints(const JsonValue &settings,
                            const std::vector<StrippedCategorySummary> &stripped);

// Canonical core default settings object (aligned 1:1 with model.cpp defaults()
// and Go DefaultIslandSettingsMap()).
JsonValue defaultSettingsObject();

// Merges a parsed settings object onto defaults and clamps out-of-range fields.
JsonValue normalizeSettingsObject(const JsonValue &input);

// Computes the deterministic SHA-256 checksum for a backup payload (settings +
// optional preferences + optional clipboard + optional dataFiles payload).
std::string computePayloadChecksum(
    const JsonValue &settings, const std::optional<JsonValue> &preferences,
    const std::optional<JsonValue> &clipboard = std::nullopt,
    const std::optional<JsonValue> &dataFiles = std::nullopt);

// Atomic write helper: writes temp file in target directory, flushes, and
// atomically replaces destination.
bool atomicWriteFile(const std::filesystem::path &path, std::string_view bytes,
                     BackupError &error);

// Detects and rolls back any uncommitted two-phase migration transaction left
// behind by a previous crash or power loss.
RecoveryResult
recoverPendingBackupTransaction(const std::filesystem::path &dataDir);

// Builds and optionally writes a sanitized, checksummed backup bundle from
// dataDir (or settingsOverride).
ExportResult exportConfigBackup(const std::filesystem::path &dataDir,
                                const std::filesystem::path &destPath = {},
                                const JsonValue *settingsOverride = nullptr);
ExportResult exportConfigBackupWithOptions(
    const std::filesystem::path &dataDir,
    const std::filesystem::path &destPath,
    const JsonValue *settingsOverride, const ExportOptions &options);

// Strictly validates backup JSON bytes (UTF-8 BOM supported, rejects
// corruption/future schema/checksum mismatch/unsafe clipboard image paths).
bool validateBackupBytes(std::string_view rawBytes, BackupBundle &outBundle,
                         BackupError &outError);

// Transactionally imports a validated backup into dataDir using a two-phase
// journal (staging + .bak backup + atomic replace + commit cleanup).
// failAfterFileIndex >= 0 is reserved for deterministic crash/rollback tests.
ImportResult importConfigBackupBytes(const std::filesystem::path &dataDir,
                                     std::string_view rawBytes,
                                     int failAfterFileIndex = -1);
ImportResult importConfigBackupFile(const std::filesystem::path &dataDir,
                                    const std::filesystem::path &srcPath);

// Atomically resets dataDir/settings.json to canonical defaults. Requires
// confirmed == true.
ResetResult factoryResetConfig(const std::filesystem::path &dataDir,
                               bool confirmed);

} // namespace island::backup
