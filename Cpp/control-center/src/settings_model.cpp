#include "center/settings_model.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>

namespace dotisle::center {

namespace {

std::string normalizeDockMode(std::string_view mode) {
    if (mode == "Side") return "Side";
    if (mode == "Taskbar") return "Taskbar";
    return "Top";
}

std::string normalizeMaterial(std::string_view mat) {
    if (mat == "LightField") return "LightField";
    if (mat == "Acrylic" || mat == "AcrylicClassic" || mat == "LiquidGlass" || mat == "Glass") return "Acrylic";
    return "SmokedCrystal";
}

double finiteOr(double v, double fallback) noexcept {
    return std::isfinite(v) ? v : fallback;
}

} // namespace

void IslandSettings::clamp() noexcept {
    dockMode = normalizeDockMode(dockMode);
    islandMaterial = normalizeMaterial(islandMaterial);
    compactWidth = std::clamp(finiteOr(compactWidth, 260.0), 140.0, 480.0);
    autoCompactMaxWidth = std::clamp(finiteOr(autoCompactMaxWidth, 420.0), 140.0, 480.0);
    if (autoCompactMaxWidth < compactWidth) {
        autoCompactMaxWidth = compactWidth;
    }
    capsuleCornerRadius = std::clamp(finiteOr(capsuleCornerRadius, 21.0), 8.0, 32.0);
    fontSize = std::clamp(finiteOr(fontSize, 14.0), 11.0, 20.0);
    islandOpacity = std::clamp(finiteOr(islandOpacity, 100.0), 25.0, 100.0);
}

bool IslandSettings::applySingleKey(std::string_view key, const json::Value& value) {
    if (key == "dockMode" && value.isString()) {
        dockMode = normalizeDockMode(value.asString());
        return true;
    }
    if (key == "HoverExpand" && value.isBool()) { hoverExpand = value.asBool(); return true; }
    if (key == "ClickAnywhereExpand" && value.isBool()) { clickAnywhereExpand = value.asBool(); return true; }
    if (key == "AlwaysOnTop" && value.isBool()) { alwaysOnTop = value.asBool(); return true; }
    if (key == "HideWhenPaused" && value.isBool()) { hideWhenPaused = value.asBool(); return true; }
    if (key == "HideIslandWhenFullscreen" && value.isBool()) { hideWhenFullscreen = value.asBool(); return true; }
    if (key == "IslandKeepVisibleEnabled" && value.isBool()) { keepVisible = value.asBool(); return true; }
    if (key == "PauseNotifications" && value.isBool()) { pauseNotifications = value.asBool(); return true; }
    if (key == "ReduceMotionEnabled" && value.isBool()) { reduceMotion = value.asBool(); return true; }
    if (key == "AutoCompactWidth" && value.isBool()) { autoCompactWidth = value.asBool(); return true; }
    if (key == "CompactWidth" && value.isNumber()) { compactWidth = value.asNumber(); clamp(); return true; }
    if (key == "AutoCompactMaxWidth" && value.isNumber()) { autoCompactMaxWidth = value.asNumber(); clamp(); return true; }
    if (key == "CapsuleCornerRadius") {
        if (value.isNull()) { capsuleCornerRadius = 21.0; return true; }
        if (value.isNumber()) { capsuleCornerRadius = value.asNumber(); clamp(); return true; }
    }
    if (key == "FontSize" && value.isNumber()) { fontSize = value.asNumber(); clamp(); return true; }
    if (key == "IslandOpacity" && value.isNumber()) { islandOpacity = value.asNumber(); clamp(); return true; }
    if (key == "IslandMaterial" && value.isString()) { islandMaterial = normalizeMaterial(value.asString()); return true; }
    if (key == "WordHighlight" && value.isBool()) { wordHighlight = value.asBool(); return true; }
    if (key == "Translation" && value.isBool()) { translation = value.asBool(); return true; }
    if (key == "CompactTranslation" && value.isBool()) { compactTranslation = value.asBool(); return true; }
    if (key == "ChineseTwoLine" && value.isBool()) { chineseTwoLine = value.asBool(); return true; }
    if (key == "SettingsTheme" && value.isString()) { settingsTheme = parseThemeMode(value.asString()); return true; }
    return false;
}

void IslandSettings::applyFromJson(const json::Object& obj) {
    for (const auto& [k, v] : obj) {
        applySingleKey(k, v);
    }
    clamp();
}

void IslandSettings::writeToJson(json::Object& obj) const {
    obj["dockMode"] = json::Value(dockMode);
    obj["TaskbarModeEnabled"] = json::Value(dockMode == "Taskbar");
    obj["HoverExpand"] = json::Value(hoverExpand);
    obj["ClickAnywhereExpand"] = json::Value(clickAnywhereExpand);
    obj["AlwaysOnTop"] = json::Value(alwaysOnTop);
    obj["HideWhenPaused"] = json::Value(hideWhenPaused);
    obj["HideIslandWhenFullscreen"] = json::Value(hideWhenFullscreen);
    obj["IslandKeepVisibleEnabled"] = json::Value(keepVisible);
    obj["PauseNotifications"] = json::Value(pauseNotifications);
    obj["ReduceMotionEnabled"] = json::Value(reduceMotion);
    obj["AutoCompactWidth"] = json::Value(autoCompactWidth);
    obj["CompactWidth"] = json::Value(compactWidth);
    obj["AutoCompactMaxWidth"] = json::Value(autoCompactMaxWidth);
    obj["CapsuleCornerRadius"] = json::Value(capsuleCornerRadius);
    obj["FontSize"] = json::Value(fontSize);
    obj["IslandOpacity"] = json::Value(islandOpacity);
    obj["IslandMaterial"] = json::Value(islandMaterial);
    obj["WordHighlight"] = json::Value(wordHighlight);
    obj["Translation"] = json::Value(translation);
    obj["CompactTranslation"] = json::Value(compactTranslation);
    obj["ChineseTwoLine"] = json::Value(chineseTwoLine);
    obj["SettingsTheme"] = json::Value(std::string(themeModeToString(settingsTheme)));
}

IslandSettings loadSettingsFile(
    const std::filesystem::path& filePath,
    json::Object* preservedRaw,
    std::string* errorOut) {
    IslandSettings result;
    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec)) {
        return result;
    }
    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs) {
        if (errorOut) *errorOut = "failed to open settings file";
        return result;
    }
    std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    std::string parseErr;
    auto parsed = json::parse(raw, &parseErr);
    if (!parsed || !parsed->isObject()) {
        if (errorOut) *errorOut = parseErr.empty() ? "settings file is not a JSON object" : parseErr;
        return result;
    }
    if (preservedRaw) {
        *preservedRaw = parsed->asObject();
    }
    result.applyFromJson(parsed->asObject());
    return result;
}

bool saveSettingsFile(
    const std::filesystem::path& filePath,
    const IslandSettings& settings,
    const json::Object* preservedRaw,
    std::string* errorOut) {
    json::Object merged = preservedRaw ? *preservedRaw : json::Object{};
    IslandSettings clamped = settings;
    clamped.clamp();
    clamped.writeToJson(merged);

    std::error_code ec;
    if (filePath.has_parent_path()) {
        std::filesystem::create_directories(filePath.parent_path(), ec);
        if (ec) {
            if (errorOut) *errorOut = "failed to create settings directory: " + ec.message();
            return false;
        }
    }

    const auto tempPath = filePath.parent_path() / (filePath.filename().string() + ".tmp");
    {
        std::ofstream ofs(tempPath, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            if (errorOut) *errorOut = "failed to create temp settings file";
            return false;
        }
        const std::string encoded = json::stringify(json::Value(std::move(merged)), true, 2) + "\n";
        ofs.write(encoded.data(), static_cast<std::streamsize>(encoded.size()));
        ofs.flush();
        if (!ofs.good()) {
            if (errorOut) *errorOut = "failed to write temp settings file";
            return false;
        }
    }

    std::filesystem::rename(tempPath, filePath, ec);
    if (ec) {
        // On Windows, rename fails if target exists in some filesystems; fallback to remove + rename
        std::error_code rmEc;
        std::filesystem::remove(filePath, rmEc);
        ec.clear();
        std::filesystem::rename(tempPath, filePath, ec);
        if (ec) {
            std::filesystem::remove(tempPath, rmEc);
            if (errorOut) *errorOut = "failed to commit settings file: " + ec.message();
            return false;
        }
    }
    return true;
}

} // namespace dotisle::center
