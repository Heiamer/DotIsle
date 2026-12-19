#pragma once

#include "cc/icons.h"
#include "cc/json.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dotisle::cc {

inline constexpr std::size_t kMaxDesktopWidgets = 16;

enum class WidgetCategory {
    All = 0,
    ClockCalendar = 1,
    MusicDesktop = 2,
    SystemMonitor = 3,
    WeatherTools = 4,
};

enum class WidgetPreviewArchetype {
    ClockDial = 0,
    CalendarGrid = 1,
    MusicWave = 2,
    SystemRings = 3,
    WeatherSun = 4,
    QuickMatrix = 5,
};

struct WidgetCatalogEntry {
    std::string_view kind;        // serde camelCase key (matches island-core & Go settings-center)
    std::string_view title;       // Chinese display name
    std::string_view description; // Concise 1-sentence Chinese description
    WidgetCategory category = WidgetCategory::ClockCalendar;
    std::string_view defaultSize; // "small" (2x2) or "medium" (4x2)
    IconId icon = IconId::Widgets;
    WidgetPreviewArchetype archetype = WidgetPreviewArchetype::QuickMatrix;
    bool supportsLarge = false; // Whether 4x4 ("large") size is supported (matches island-core supportsLargeWidget)
};

struct DisplayInfo {
    std::string id;
    std::string device;
    std::string label;
    bool primary = false;
};

struct DesktopWidgetItem {
    std::string id;
    std::string kind = "clock";
    std::string size = "medium";        // "small" | "medium" | "large"
    std::string material = "solidDark"; // "solidDark" | "solidLight" | "couiLight" | "couiDark"
    double opacity = 1.0;               // 0.05..1.0
    double scale = 1.25;                // 0.75..2.0
    int x = 24;
    int y = 24;
    std::string displayId; // displayPosition.display (empty = primary display)
    bool hidden = false;
    bool locked = false;
    std::string stackId;
    int stackOrder = 0;

    // Preserves all unknown/nested keys (e.g. config, revision, custom fields) verbatim.
    JsonValue raw = JsonValue::object();

    void clamp();
    [[nodiscard]] JsonValue toJson() const;
    static DesktopWidgetItem fromJson(const JsonValue& obj, bool darkDefault = true);
};

// Returns all 42 built-in DotIsle desktop widget catalog entries in deterministic order.
[[nodiscard]] const std::vector<WidgetCatalogEntry>& widgetCatalog();

// Finds a catalog entry by serde camelCase kind (case-sensitive). Returns nullptr if not found.
[[nodiscard]] const WidgetCatalogEntry* findWidgetCatalogEntry(std::string_view kind) noexcept;

// Filters catalog entries by category.
[[nodiscard]] std::vector<const WidgetCatalogEntry*> filterWidgetCatalog(WidgetCategory category);

// Returns count of widgets in the given category.
[[nodiscard]] std::size_t widgetCategoryCount(WidgetCategory category) noexcept;

// Returns Chinese display label for category.
[[nodiscard]] std::string_view widgetCategoryLabel(WidgetCategory category) noexcept;

// Returns Chinese display name for a widget kind (falls back to kind string).
[[nodiscard]] std::string widgetKindDisplayName(std::string_view kind);

// Normalizes size key to "small", "medium", or "large".
[[nodiscard]] std::string normalizeWidgetSize(std::string_view size);

// Returns whether the widget kind supports the 4x4 ("large") size in DotIsle 5.6.3.
[[nodiscard]] bool widgetSupportsLargeSize(std::string_view kind) noexcept;

// Returns the number of available size presets for a widget kind (3 if large-capable, else 2).
[[nodiscard]] int widgetSizeOptionCount(std::string_view kind) noexcept;

// Resolves a requested size for a specific widget kind, falling back "large" -> "medium" when unsupported.
[[nodiscard]] std::string resolveWidgetSizeForKind(std::string_view kind, std::string_view size);

// Returns grid span label ("2×2", "4×2", "4×4") matching apple-widget-craft half-cell grid.
[[nodiscard]] std::string_view widgetSizeGridLabel(std::string_view size) noexcept;

// Returns short Chinese size label ("小", "大", "特大").
[[nodiscard]] std::string_view widgetSizeShortLabel(std::string_view size) noexcept;

// Returns pixel dimensions {width, height} in DIP for the given size.
[[nodiscard]] std::pair<int, int> widgetSizeDimensions(std::string_view size) noexcept;

// Normalizes material key to "solidDark", "solidLight", "couiLight", or "couiDark"
// (maps legacy "m3eLight" -> "couiLight", "m3eDark" -> "couiDark", and legacy lumen/acrylic).
[[nodiscard]] std::string normalizeWidgetMaterial(std::string_view material, bool darkDefault = true);

// Returns true when material is an independent ColorOS 17 widget theme ("couiLight" / "couiDark").
[[nodiscard]] bool isCouiWidgetMaterial(std::string_view material) noexcept;

// Maps material key <-> segmented control index (0=solidDark, 1=solidLight, 2=couiLight, 3=couiDark).
[[nodiscard]] int widgetMaterialIndex(std::string_view material) noexcept;
[[nodiscard]] std::string_view widgetMaterialFromIndex(int index) noexcept;

// Returns Chinese display label for material ("纯黑曜石" / "纯白极简" / "ColorOS 17 浅色" / "ColorOS 17 深色").
[[nodiscard]] std::string_view widgetMaterialDisplayLabel(std::string_view material) noexcept;

// Resolves human-readable display label for a widget's target displayId.
[[nodiscard]] std::string resolveWidgetDisplayLabel(const std::vector<DisplayInfo>& displays,
                                                    std::string_view savedDisplayId);

// Computes snapped {x, y} coordinates for 4 desktop corner presets (0=TL, 1=TR, 2=BL, 3=BR).
[[nodiscard]] std::pair<int, int> computeSnapPosition(int cornerIndex, std::string_view size, double scale,
                                                      int screenW = 1920, int screenH = 1080) noexcept;

} // namespace dotisle::cc
