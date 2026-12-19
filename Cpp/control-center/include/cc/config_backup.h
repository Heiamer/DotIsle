#pragma once

#include "cc/json.h"
#include "cc/settings_store.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dotisle::cc {

inline constexpr int kConfigBackupSchemaVersion = 1;
inline constexpr std::string_view kConfigBackupAppName = "DotIsle";
inline constexpr std::size_t kDefaultMaxAutoBackups = 10;

struct BackupEntryInfo {
    std::filesystem::path path;
    std::string filename;
    std::string exportedAt; // ISO-8601 UTC string, e.g. 2026-12-19T04:20:00Z
    std::string kind;       // "manual", "pre-import", "pre-reset", or "raw"
    std::uint64_t sequence = 0;
    std::uint64_t fileSize = 0;
    bool valid = false;
    bool isAutoBackup = false;
};

struct BackupValidationResult {
    bool valid = false;
    bool isRawSettingsJson = false;
    int schemaVersion = 0;
    std::uint64_t sequence = 0;
    std::string exportedAt;
    std::string kind;
    std::string checksum;
    std::string error;
    JsonValue files = JsonValue::object(); // map of relative filename -> JsonValue
};

struct BackupOperationResult {
    bool success = false;
    std::string message;
    std::string error;
    std::filesystem::path backupPath;       // exported file or auto-rollback backup created
    std::filesystem::path restoredFromPath; // source file restored from (for import / restoreLatest)
    std::vector<std::string> restoredFiles; // list of filenames written or cleaned
    std::size_t backupCountAfter = 0;
};

// Pure C++23 FIPS 180-4 SHA-256 returning 64 lowercase hex characters.
[[nodiscard]] std::string sha256Hex(std::string_view data);

// Returns current UTC timestamp in ISO-8601 format (YYYY-MM-DDTHH:MM:SSZ).
[[nodiscard]] std::string currentUtcIso8601();

// Suggests a timestamped backup filename (e.g. dotisle-backup-20261219-042000.json).
[[nodiscard]] std::string suggestBackupFilename();

// Returns the directory where automatic protection backups are stored (<dataDir>/backups).
[[nodiscard]] std::filesystem::path backupDirectoryFor(const std::filesystem::path& dataDir);

// Validates a backup JSON string (supports both versioned DotIsle backup envelopes and raw settings.json).
[[nodiscard]] BackupValidationResult validateBackupJson(std::string_view jsonText);

// Reads and validates a backup file on disk.
[[nodiscard]] BackupValidationResult validateBackupFile(const std::filesystem::path& sourcePath);

// Exports a versioned, SHA-256 checksummed JSON backup package covering Data/settings.json
// (verbatim lossless) and any discovered managed desktop widget config files (widgets.json, desktop_widgets.json).
[[nodiscard]] BackupOperationResult exportConfigBackup(const std::filesystem::path& dataDir,
                                                       const std::filesystem::path& targetPath,
                                                       const SettingsStore* fallbackStore = nullptr,
                                                       std::string_view kind = "manual");

// Creates an automatic protection backup inside <dataDir>/backups/<kindPrefix>-<timestamp>.json
// and prunes older auto-backups beyond maxAutoBackups.
[[nodiscard]] BackupOperationResult createAutoBackup(const std::filesystem::path& dataDir, std::string_view kindPrefix,
                                                     const SettingsStore* fallbackStore = nullptr,
                                                     std::size_t maxAutoBackups = kDefaultMaxAutoBackups);

// Prunes auto-backups (pre-import-* and pre-reset-*) in <dataDir>/backups/ keeping at most maxAutoBackups newest files.
std::size_t pruneAutoBackups(const std::filesystem::path& dataDir, std::size_t maxAutoBackups = kDefaultMaxAutoBackups);

// Lists backup files in <dataDir>/backups/ sorted newest-first.
[[nodiscard]] std::vector<BackupEntryInfo> listBackups(const std::filesystem::path& dataDir);

// Validates sourcePath, creates a pre-import rollback backup, atomically writes restored config files,
// and refreshes `store` losslessly.
[[nodiscard]] BackupOperationResult importConfigBackup(const std::filesystem::path& dataDir,
                                                       const std::filesystem::path& sourcePath, SettingsStore& store,
                                                       std::size_t maxAutoBackups = kDefaultMaxAutoBackups);

// Creates a pre-reset rollback backup, resets Data/settings.json to clean factory defaults,
// removes managed desktop widget layout files, and refreshes `store`.
[[nodiscard]] BackupOperationResult resetConfigToDefaults(const std::filesystem::path& dataDir, SettingsStore& store,
                                                          std::size_t maxAutoBackups = kDefaultMaxAutoBackups);

// Finds the newest valid backup in <dataDir>/backups/ and restores it.
[[nodiscard]] BackupOperationResult restoreLatestBackup(const std::filesystem::path& dataDir, SettingsStore& store,
                                                        std::size_t maxAutoBackups = kDefaultMaxAutoBackups);

} // namespace dotisle::cc
