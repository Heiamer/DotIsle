#include "cc/settings_store.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace dotisle::cc {

namespace {

bool readBool(const JsonValue& obj, std::string_view key, bool fallback) {
    if (const auto* v = obj.find(key); v && v->isBool()) return v->asBool();
    return fallback;
}

int readInt(const JsonValue& obj, std::string_view key, int fallback) {
    if (const auto* v = obj.find(key); v && v->isNumber()) {
        return static_cast<int>(std::lround(v->asNumber()));
    }
    return fallback;
}

std::string readStr(const JsonValue& obj, std::string_view key, std::string fallback) {
    if (const auto* v = obj.find(key); v && v->isString() && !v->asString().empty()) {
        return v->asString();
    }
    return fallback;
}

} // namespace

SettingsStore::SettingsStore() : raw_(JsonValue::object()) {
    syncToRaw();
}

void SettingsStore::clampSettings() {
    settings_.islandOpacity = std::clamp(settings_.islandOpacity, 30, 100);
    settings_.compactWidth = std::clamp(settings_.compactWidth, 180, 420);
    settings_.capsuleCornerRadius = std::clamp(settings_.capsuleCornerRadius, 8, 32);
    settings_.fontSize = std::clamp(settings_.fontSize, 12, 22);

    if (settings_.dockMode != "Top" && settings_.dockMode != "Side" && settings_.dockMode != "Taskbar") {
        settings_.dockMode = "Top";
    }
    if (settings_.islandMaterial != "SmokedCrystal" &&
        settings_.islandMaterial != "LightField" &&
        settings_.islandMaterial != "AcrylicClassic") {
        settings_.islandMaterial = "SmokedCrystal";
    }
    if (settings_.settingsTheme != "Light" &&
        settings_.settingsTheme != "Dark" &&
        settings_.settingsTheme != "System") {
        settings_.settingsTheme = "Light";
    }
    if (settings_.desktopWidgets.size() > kMaxDesktopWidgets) {
        settings_.desktopWidgets.resize(kMaxDesktopWidgets);
    }
    for (auto& w : settings_.desktopWidgets) {
        w.clamp();
    }
}

void SettingsStore::applyFromJsonObject(const JsonValue& obj) {
    if (!obj.isObject()) return;

    // Merge incoming keys into raw_ so unknown keys are preserved verbatim
    for (const auto& [k, v] : obj.asObject()) {
        raw_.set(k, v);
    }

    settings_.alwaysOnTop = readBool(raw_, "AlwaysOnTop", settings_.alwaysOnTop);
    settings_.hideWhenFullscreen = readBool(raw_, "HideIslandWhenFullscreen", settings_.hideWhenFullscreen);
    settings_.animation = readBool(raw_, "Animation", settings_.animation);
    settings_.hoverExpand = readBool(raw_, "HoverExpand", settings_.hoverExpand);
    settings_.clickAnywhereExpand = readBool(raw_, "ClickAnywhereExpand", settings_.clickAnywhereExpand);
    settings_.hideWhenPaused = readBool(raw_, "HideWhenPaused", settings_.hideWhenPaused);

    settings_.dockMode = readStr(raw_, "dockMode", settings_.dockMode);
    if (readBool(raw_, "TaskbarModeEnabled", false) && !raw_.find("dockMode")) {
        settings_.dockMode = "Taskbar";
    }
    settings_.islandOpacity = readInt(raw_, "IslandOpacity", settings_.islandOpacity);
    settings_.compactWidth = readInt(raw_, "CompactWidth", settings_.compactWidth);
    settings_.capsuleCornerRadius = readInt(raw_, "CapsuleCornerRadius", settings_.capsuleCornerRadius);
    settings_.fontSize = readInt(raw_, "FontSize", settings_.fontSize);

    settings_.islandMaterial = readStr(raw_, "IslandMaterial", settings_.islandMaterial);
    settings_.translation = readBool(raw_, "Translation", settings_.translation);
    settings_.wordHighlight = readBool(raw_, "WordHighlight", settings_.wordHighlight);
    settings_.chineseTwoLine = readBool(raw_, "ChineseTwoLine", settings_.chineseTwoLine);
    settings_.reduceMotion = readBool(raw_, "ReduceMotionEnabled", settings_.reduceMotion);
    settings_.settingsTheme = readStr(raw_, "SettingsTheme", settings_.settingsTheme);
    settings_.widgetSystemEnabled = readBool(raw_, "WidgetSystemEnabled", settings_.widgetSystemEnabled);

    if (const auto* arr = obj.find("DesktopWidgets"); arr && arr->isArray()) {
        settings_.desktopWidgets.clear();
        const bool darkDefault = (settings_.settingsTheme == "Dark");
        for (const auto& entry : arr->asArray()) {
            if (!entry.isObject()) continue;
            if (settings_.desktopWidgets.size() >= kMaxDesktopWidgets) break;
            settings_.desktopWidgets.push_back(DesktopWidgetItem::fromJson(entry, darkDefault));
        }
    }

    clampSettings();
}

bool SettingsStore::loadFromJson(std::string_view jsonText) {
    auto parsed = parseJson(jsonText);
    if (!parsed || !parsed->isObject()) return false;
    raw_ = std::move(*parsed);
    applyFromJsonObject(raw_);
    return true;
}

bool SettingsStore::loadFromFile(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return loadFromJson(ss.str());
}

void SettingsStore::syncToRaw() {
    clampSettings();
    raw_.set("AlwaysOnTop", settings_.alwaysOnTop);
    raw_.set("HideIslandWhenFullscreen", settings_.hideWhenFullscreen);
    raw_.set("Animation", settings_.animation);
    raw_.set("HoverExpand", settings_.hoverExpand);
    raw_.set("ClickAnywhereExpand", settings_.clickAnywhereExpand);
    raw_.set("HideWhenPaused", settings_.hideWhenPaused);

    raw_.set("dockMode", settings_.dockMode);
    raw_.set("TaskbarModeEnabled", settings_.dockMode == "Taskbar");
    raw_.set("IslandOpacity", settings_.islandOpacity);
    raw_.set("CompactWidth", settings_.compactWidth);
    raw_.set("CapsuleCornerRadius", settings_.capsuleCornerRadius);
    raw_.set("FontSize", settings_.fontSize);

    raw_.set("IslandMaterial", settings_.islandMaterial);
    raw_.set("ClassicCapsuleMaterial", settings_.islandMaterial);
    raw_.set("Translation", settings_.translation);
    raw_.set("WordHighlight", settings_.wordHighlight);
    raw_.set("ChineseTwoLine", settings_.chineseTwoLine);
    raw_.set("ReduceMotionEnabled", settings_.reduceMotion);
    raw_.set("SettingsTheme", settings_.settingsTheme);
    raw_.set("WidgetSystemEnabled", settings_.widgetSystemEnabled);

    JsonArray widgetsArr;
    widgetsArr.reserve(settings_.desktopWidgets.size());
    for (const auto& w : settings_.desktopWidgets) {
        widgetsArr.push_back(w.toJson());
    }
    raw_.set("DesktopWidgets", JsonValue(std::move(widgetsArr)));
}

std::string SettingsStore::toJsonString(bool pretty) {
    syncToRaw();
    return stringifyJson(raw_, pretty);
}

bool SettingsStore::saveToFile(const std::filesystem::path& path) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return false;
    }
    const auto payload = toJsonString(true) + "\n";
    auto tmpPath = path;
    tmpPath += ".tmp";
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        ofs.flush();
        if (!ofs.good()) return false;
    }
    std::filesystem::rename(tmpPath, path, ec);
    if (ec) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
    return true;
}

} // namespace dotisle::cc
