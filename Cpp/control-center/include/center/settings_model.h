#pragma once
#include "center/json_util.h"
#include "center/theme.h"
#include <filesystem>
#include <string>
#include <string_view>

namespace dotisle::center {

// Core Island settings subset compatible with Cpp/island-core's Data/settings.json.
// Unknown keys in settings.json are preserved on save so Go/settings-center and island-core
// fields are never lost during Phase 1 coexistence.
struct IslandSettings {
    // Docking & interaction
    std::string dockMode = "Top";           // "Top" | "Side" | "Taskbar"
    bool hoverExpand = false;               // HoverExpand
    bool clickAnywhereExpand = true;        // ClickAnywhereExpand
    bool alwaysOnTop = true;                // AlwaysOnTop
    bool hideWhenPaused = true;             // HideWhenPaused
    bool hideWhenFullscreen = true;         // HideIslandWhenFullscreen
    bool keepVisible = false;               // IslandKeepVisibleEnabled
    bool pauseNotifications = false;        // PauseNotifications
    bool reduceMotion = false;              // ReduceMotionEnabled

    // Dimensions & typography
    bool autoCompactWidth = true;           // AutoCompactWidth
    double compactWidth = 260.0;            // CompactWidth [140..480]
    double autoCompactMaxWidth = 420.0;     // AutoCompactMaxWidth [140..480]
    double capsuleCornerRadius = 21.0;      // CapsuleCornerRadius [8..32]
    double fontSize = 14.0;                 // FontSize [11..20]
    double islandOpacity = 100.0;           // IslandOpacity [25..100]

    // Lyrics & material
    std::string islandMaterial = "SmokedCrystal"; // "SmokedCrystal" | "LightField" | "Acrylic"
    bool wordHighlight = true;              // WordHighlight
    bool translation = true;                // Translation
    bool compactTranslation = true;         // CompactTranslation
    bool chineseTwoLine = true;             // ChineseTwoLine

    // Control Center theme preference (SettingsTheme in settings.json)
    ThemeMode settingsTheme = ThemeMode::System;

    void clamp() noexcept;
    void applyFromJson(const json::Object& obj);
    void writeToJson(json::Object& obj) const;
    bool applySingleKey(std::string_view key, const json::Value& value);
};

// Loads settings.json from dataDir, preserving any unknown keys in preservedRaw (optional).
[[nodiscard]] IslandSettings loadSettingsFile(
    const std::filesystem::path& filePath,
    json::Object* preservedRaw = nullptr,
    std::string* errorOut = nullptr);

// Atomically writes settings.json, merging updated core keys into preservedRaw so
// non-migrated island-core settings remain intact.
[[nodiscard]] bool saveSettingsFile(
    const std::filesystem::path& filePath,
    const IslandSettings& settings,
    const json::Object* preservedRaw = nullptr,
    std::string* errorOut = nullptr);

} // namespace dotisle::center
