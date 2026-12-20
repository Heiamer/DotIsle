#pragma once

#include "cc/json.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dotisle::cc {

struct HotkeySlotSpec {
    std::string_view key;
    std::string_view title;
    std::string_view subtitle;
    std::string_view defaultCombo;
    std::string_view suggestedPreset;
};

struct HotkeyConfig {
    std::string quickReminder;
    std::string islandExpand;
    std::string islandToggleVisible;
    std::string islandCycle;
    std::string clipboard = "Ctrl+Shift+V";
};

struct HotkeyConflictResult {
    bool hasConflict = false;
    std::string conflictingKey;
    std::string conflictingTitle;
    std::string message;
};

struct SoftwareUpdateState {
    std::string phase =
        "idle"; // idle, checking, available, downloading, switching, verifying, ready, applying, restarting, completed, failed, cancelled, skipped
    std::string version;
    std::string message;
    std::string releaseNotes;
    std::uint64_t receivedBytes = 0;
    std::uint64_t totalBytes = 0;

    [[nodiscard]] static SoftwareUpdateState fromJson(const JsonValue& obj);
    [[nodiscard]] static SoftwareUpdateState fromJson(const JsonValue& obj, const SoftwareUpdateState& fallback);
};

struct UpdateActionSpec {
    std::string label;
    std::string command;
    bool enabled = true;
};

// Returns all 5 real global hotkey slots matching Cpp/island-core/src/model.cpp.
[[nodiscard]] const std::vector<HotkeySlotSpec>& hotkeyCatalog();
[[nodiscard]] const HotkeySlotSpec* findHotkeySpec(std::string_view key);

// Normalizes a hotkey combo string (e.g. "ctrl + shift + v" -> "Ctrl+Shift+V").
// Empty input returns empty string (clears/disables hotkey).
// Returns std::nullopt if invalid (missing modifier or unsupported key).
[[nodiscard]] std::optional<std::string> normalizeHotkeyCombo(std::string_view raw);

// Checks whether assigning `normalizedCombo` to `targetKey` conflicts with another slot.
[[nodiscard]] HotkeyConflictResult checkHotkeyConflict(const HotkeyConfig& config, std::string_view targetKey,
                                                       std::string_view normalizedCombo);

// Returns a user-facing status label for a hotkey row.
[[nodiscard]] std::string formatHotkeyStatusBadge(std::string_view combo, bool active, bool knownActiveState,
                                                  std::string_view errorText = {});

// Returns the default value for a hotkey key.
[[nodiscard]] std::string defaultHotkeyForKey(std::string_view key);

// Cycles through preset combos for a slot (used when clicking a hotkey row in pointer-only mode).
[[nodiscard]] std::string nextPresetHotkeyForKey(std::string_view key, std::string_view currentCombo);

// Software update helpers matching Go/settings-center/ui/pages_leaves.go & settings_default.go.
[[nodiscard]] bool isUpdateChannelLocked(std::string_view phase) noexcept;
[[nodiscard]] std::string updateStatusTitle(std::string_view phase, std::string_view version = {});
[[nodiscard]] std::string updateStatusDetail(const SoftwareUpdateState& state);
[[nodiscard]] UpdateActionSpec updatePrimaryAction(std::string_view phase);
[[nodiscard]] float updateProgressFraction(const SoftwareUpdateState& state) noexcept;

// Start page & update channel/source normalization helpers.
[[nodiscard]] std::string normalizeStartPage(std::string_view raw);
[[nodiscard]] int startPageIndex(std::string_view page) noexcept;
[[nodiscard]] std::string startPageByIndex(int index);

[[nodiscard]] std::string normalizeUpdateChannel(std::string_view raw);
[[nodiscard]] std::string normalizeUpdateSource(std::string_view raw);

} // namespace dotisle::cc
