#include "cc/multi_monitor_plugin_model.h"
#include "cc/i18n.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>

namespace dotisle::cc {

namespace {

constexpr std::size_t kMaxLocalManifestBytes = 64u * 1024u;
constexpr std::size_t kMaxLocalPlugins = 64;

bool isValidId(std::string_view id) noexcept {
    if (id.empty() || id.size() > 64) return false;
    if (id.front() == '.' || id.back() == '.' || id.contains("..")) return false;
    for (unsigned char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

std::string normalizeMode(std::string_view mode) {
    if (mode == "FollowCursor" || mode == "IndependentPerMonitor") return std::string(mode);
    return "PrimaryOnly";
}

std::string normalizeAnchor(std::string_view anchor) {
    if (anchor == "TopLeft" || anchor == "TopRight" || anchor == "LeftEdge" || anchor == "RightEdge" ||
        anchor == "Taskbar") {
        return std::string(anchor);
    }
    return "TopCenter";
}

std::string normalizeVisibility(std::string_view vis) {
    if (vis == "AlwaysShow" || vis == "OnlyWhenActive") return std::string(vis);
    return "HideOnFullscreen";
}

std::string normalizeSyncMode(std::string_view sm) {
    if (sm == "Independent") return "Independent";
    return "MirrorPrimary";
}

std::string pathToUtf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

} // namespace

void MonitorIslandPolicyItem::clamp() {
    anchor = normalizeAnchor(anchor);
    offsetX = std::clamp(offsetX, -2000, 2000);
    offsetY = std::clamp(offsetY, -2000, 2000);
    visibility = normalizeVisibility(visibility);
    syncMode = normalizeSyncMode(syncMode);
    if (cardWhitelist.size() > 32) cardWhitelist.resize(32);
}

JsonValue MonitorIslandPolicyItem::toJson() const {
    JsonValue obj = JsonValue::object();
    obj.set("monitorId", monitorId);
    obj.set("enabled", enabled);
    obj.set("anchor", anchor);
    obj.set("offsetX", offsetX);
    obj.set("offsetY", offsetY);
    obj.set("visibility", visibility);
    obj.set("syncMode", syncMode);
    JsonArray wl;
    for (const auto& c : cardWhitelist) {
        if (!c.empty()) wl.push_back(JsonValue(c));
    }
    obj.set("cardWhitelist", JsonValue(std::move(wl)));
    return obj;
}

MonitorIslandPolicyItem MonitorIslandPolicyItem::fromJson(const JsonValue& obj) {
    MonitorIslandPolicyItem out{};
    if (!obj.isObject()) return out;
    if (const auto* v = obj.find("monitorId"); v && v->isString()) out.monitorId = v->asString();
    if (const auto* v = obj.find("enabled"); v && v->isBool()) out.enabled = v->asBool();
    if (const auto* v = obj.find("anchor"); v && v->isString()) out.anchor = v->asString();
    if (const auto* v = obj.find("offsetX"); v && v->isNumber()) {
        out.offsetX = static_cast<int>(std::llround(v->asNumber()));
    }
    if (const auto* v = obj.find("offsetY"); v && v->isNumber()) {
        out.offsetY = static_cast<int>(std::llround(v->asNumber()));
    }
    if (const auto* v = obj.find("visibility"); v && v->isString()) out.visibility = v->asString();
    if (const auto* v = obj.find("syncMode"); v && v->isString()) out.syncMode = v->asString();
    if (const auto* arr = obj.find("cardWhitelist"); arr && arr->isArray()) {
        for (const auto& item : arr->asArray()) {
            if (item.isString() && !item.asString().empty()) {
                out.cardWhitelist.push_back(item.asString());
            }
        }
    }
    out.clamp();
    return out;
}

const MonitorIslandPolicyItem* MultiMonitorSettings::findPolicy(std::string_view monitorId) const noexcept {
    for (const auto& p : monitors) {
        if (p.monitorId == monitorId) return &p;
    }
    return nullptr;
}

MonitorIslandPolicyItem MultiMonitorSettings::policyFor(std::string_view monitorId) const {
    if (const auto* found = findPolicy(monitorId)) return *found;
    MonitorIslandPolicyItem def{};
    def.monitorId = std::string(monitorId);
    return def;
}

void MultiMonitorSettings::upsertPolicy(MonitorIslandPolicyItem policy) {
    policy.clamp();
    if (policy.monitorId.empty()) return;
    for (auto& existing : monitors) {
        if (existing.monitorId == policy.monitorId) {
            existing = std::move(policy);
            return;
        }
    }
    if (monitors.size() < 32) {
        monitors.push_back(std::move(policy));
    }
}

void MultiMonitorSettings::clamp() {
    mode = normalizeMode(mode);
    std::vector<MonitorIslandPolicyItem> deduped;
    deduped.reserve(std::min<std::size_t>(monitors.size(), 32));
    for (auto& p : monitors) {
        p.clamp();
        if (p.monitorId.empty()) continue;
        auto it = std::ranges::find_if(deduped, [&](const auto& x) { return x.monitorId == p.monitorId; });
        if (it != deduped.end()) {
            *it = std::move(p);
        } else if (deduped.size() < 32) {
            deduped.push_back(std::move(p));
        }
    }
    monitors = std::move(deduped);
}

JsonValue MultiMonitorSettings::toJson() const {
    JsonValue obj = JsonValue::object();
    obj.set("mode", mode);
    JsonArray arr;
    for (const auto& p : monitors) {
        arr.push_back(p.toJson());
    }
    obj.set("monitors", JsonValue(std::move(arr)));
    return obj;
}

MultiMonitorSettings MultiMonitorSettings::fromJson(const JsonValue& obj, const MultiMonitorSettings& fallback) {
    MultiMonitorSettings out = fallback;
    if (!obj.isObject()) {
        out.clamp();
        return out;
    }
    if (const auto* v = obj.find("mode"); v && v->isString()) out.mode = v->asString();
    if (const auto* arr = obj.find("monitors"); arr && arr->isArray()) {
        out.monitors.clear();
        for (const auto& entry : arr->asArray()) {
            if (!entry.isObject()) continue;
            auto item = MonitorIslandPolicyItem::fromJson(entry);
            if (!item.monitorId.empty()) out.upsertPolicy(std::move(item));
        }
    }
    out.clamp();
    return out;
}

PluginCardManifestItem PluginCardManifestItem::fromJson(const JsonValue& obj) {
    PluginCardManifestItem out{};
    if (!obj.isObject()) return out;
    if (const auto* v = obj.find("id"); v && v->isString()) out.id = v->asString();
    if (const auto* v = obj.find("name"); v && v->isString()) out.name = v->asString();
    if (const auto* v = obj.find("version"); v && v->isString()) out.version = v->asString();
    if (const auto* v = obj.find("author"); v && v->isString()) out.author = v->asString();
    if (const auto* v = obj.find("description"); v && v->isString()) out.description = v->asString();
    if (const auto* v = obj.find("entryType"); v && v->isString()) out.entryType = v->asString();
    if (const auto* v = obj.find("refreshIntervalMs"); v && v->isNumber()) {
        out.refreshIntervalMs = std::clamp(static_cast<int>(std::llround(v->asNumber())), 500, 300000);
    }
    if (const auto* v = obj.find("defaultEnabled"); v && v->isBool()) out.defaultEnabled = v->asBool();
    if (const auto* v = obj.find("enabled"); v && v->isBool())
        out.enabled = v->asBool();
    else
        out.enabled = out.defaultEnabled;
    if (const auto* v = obj.find("error"); v && v->isString()) out.error = v->asString();
    if (const auto* v = obj.find("activeCardCount"); v && v->isNumber()) {
        out.activeCardCount = std::max(0, static_cast<int>(std::llround(v->asNumber())));
    }
    if (const auto* arr = obj.find("permissions"); arr && arr->isArray()) {
        for (const auto& entry : arr->asArray()) {
            if (entry.isString() && !entry.asString().empty()) {
                out.permissions.push_back(entry.asString());
            }
        }
    }
    return out;
}

JsonValue PluginCardActionItem::toJson() const {
    JsonValue obj = JsonValue::object();
    obj.set("id", id);
    obj.set("label", label);
    obj.set("style", style);
    obj.set("enabled", enabled);
    return obj;
}

PluginCardActionItem PluginCardActionItem::fromJson(const JsonValue& obj) {
    PluginCardActionItem out{};
    if (!obj.isObject()) return out;
    if (const auto* v = obj.find("id"); v && v->isString()) out.id = v->asString();
    if (const auto* v = obj.find("label"); v && v->isString()) out.label = v->asString();
    if (const auto* v = obj.find("style"); v && v->isString()) out.style = v->asString();
    if (const auto* v = obj.find("enabled"); v && v->isBool()) out.enabled = v->asBool();
    return out;
}

PluginCardRuntimeItem PluginCardRuntimeItem::fromJson(const JsonValue& obj) {
    PluginCardRuntimeItem out{};
    if (!obj.isObject()) return out;
    if (const auto* v = obj.find("cardId"); v && v->isString()) out.cardId = v->asString();
    if (const auto* v = obj.find("pluginId"); v && v->isString()) out.pluginId = v->asString();
    if (const auto* v = obj.find("title"); v && v->isString()) out.title = v->asString();
    if (const auto* v = obj.find("subtitle"); v && v->isString()) out.subtitle = v->asString();
    if (const auto* v = obj.find("badge"); v && v->isString()) out.badge = v->asString();
    if (const auto* v = obj.find("progress"); v && v->isNumber()) out.progress = v->asNumber();
    if (const auto* v = obj.find("accentColor"); v && v->isString()) out.accentColor = v->asString();
    if (const auto* v = obj.find("compactText"); v && v->isString()) out.compactText = v->asString();
    if (const auto* v = obj.find("expiresInMs"); v && v->isNumber()) {
        out.expiresInMs = std::max<std::int64_t>(0, static_cast<std::int64_t>(std::llround(v->asNumber())));
    }
    if (const auto* arr = obj.find("actions"); arr && arr->isArray()) {
        for (const auto& entry : arr->asArray()) {
            if (entry.isObject()) out.actions.push_back(PluginCardActionItem::fromJson(entry));
        }
    }
    return out;
}

bool PluginSettings::isEnabled(std::string_view pluginId, bool defaultEnabled) const noexcept {
    auto it = enabledOverrides.find(std::string(pluginId));
    return it != enabledOverrides.end() ? it->second : defaultEnabled;
}

void PluginSettings::setEnabled(std::string_view pluginId, bool enabled) {
    if (!isValidId(pluginId)) return;
    enabledOverrides.insert_or_assign(std::string(pluginId), enabled);
}

void PluginSettings::clamp() {
    std::erase_if(enabledOverrides, [](const auto& kv) { return !isValidId(kv.first); });
}

JsonValue PluginSettings::toJson() const {
    JsonValue obj = JsonValue::object();
    JsonValue en = JsonValue::object();
    for (const auto& [id, val] : enabledOverrides) {
        if (isValidId(id)) en.set(id, val);
    }
    obj.set("enabled", std::move(en));
    return obj;
}

PluginSettings PluginSettings::fromJson(const JsonValue& obj, const PluginSettings& fallback) {
    PluginSettings out = fallback;
    if (!obj.isObject()) {
        out.clamp();
        return out;
    }
    if (const auto* en = obj.find("enabled"); en && en->isObject()) {
        out.enabledOverrides.clear();
        for (const auto& [id, val] : en->asObject()) {
            if (isValidId(id) && val.isBool()) {
                out.enabledOverrides.emplace(id, val.asBool());
            }
        }
    }
    out.clamp();
    return out;
}

int multiMonitorModeIndex(std::string_view mode) noexcept {
    if (mode == "FollowCursor") return 1;
    if (mode == "IndependentPerMonitor") return 2;
    return 0;
}

std::string_view multiMonitorModeFromIndex(int index) noexcept {
    if (index == 1) return "FollowCursor";
    if (index == 2) return "IndependentPerMonitor";
    return "PrimaryOnly";
}

std::string_view multiMonitorModeLabel(std::string_view mode) noexcept {
    if (mode == "FollowCursor") return "跟随光标";
    if (mode == "IndependentPerMonitor") return "多屏独立岛";
    return "仅主屏";
}

std::string_view visibilityRuleLabel(std::string_view rule) noexcept {
    if (rule == "AlwaysShow") return "始终显示";
    if (rule == "OnlyWhenActive") return "仅焦点屏";
    return "全屏隐藏";
}

std::string_view cardSyncModeLabel(std::string_view syncMode) noexcept {
    if (syncMode == "Independent") return "独立卡片";
    return "镜像主屏";
}

std::string formatPermissionsSummary(const std::vector<std::string>& permissions) {
    if (permissions.empty()) return i18n::tr("cc.plugin.no_special_perms", "无特殊权限");
    std::string out;
    const std::size_t limit = std::min<std::size_t>(permissions.size(), 3);
    for (std::size_t i = 0; i < limit; ++i) {
        if (i > 0) out += " · ";
        out += permissions[i];
    }
    if (permissions.size() > limit) {
        out += " +" + std::to_string(permissions.size() - limit);
    }
    return out;
}

std::vector<PluginCardManifestItem> discoverLocalPlugins(const std::filesystem::path& dataDir,
                                                         const PluginSettings& pluginSettings) {
    std::vector<PluginCardManifestItem> result;
    if (dataDir.empty()) return result;

    const auto pluginsRoot = dataDir / "plugins";
    std::error_code ec;
    if (!std::filesystem::exists(pluginsRoot, ec) || !std::filesystem::is_directory(pluginsRoot, ec)) {
        return result;
    }
    const auto normRoot = std::filesystem::weakly_canonical(pluginsRoot, ec);
    if (ec || normRoot.empty()) return result;

    std::vector<std::filesystem::path> subdirs;
    for (const auto& entry : std::filesystem::directory_iterator(pluginsRoot, ec)) {
        if (ec) break;
        if (!entry.is_directory(ec) || ec) continue;
        subdirs.push_back(entry.path());
    }
    std::ranges::sort(subdirs);

    for (const auto& sub : subdirs) {
        if (result.size() >= kMaxLocalPlugins) break;
        const auto normSub = std::filesystem::weakly_canonical(sub, ec);
        if (ec || normSub.parent_path() != normRoot) continue;
        const std::string dirId = pathToUtf8(normSub.filename());
        if (!isValidId(dirId)) continue;

        const auto manifestPath = normSub / "manifest.json";
        if (!std::filesystem::is_regular_file(manifestPath, ec) || ec) continue;
        const auto sz = std::filesystem::file_size(manifestPath, ec);
        if (ec || sz > kMaxLocalManifestBytes) continue;

        std::ifstream ifs(manifestPath, std::ios::binary);
        if (!ifs) continue;
        std::string raw(static_cast<std::size_t>(sz), '\0');
        if (sz > 0) {
            ifs.read(raw.data(), static_cast<std::streamsize>(sz));
            raw.resize(static_cast<std::size_t>(ifs.gcount()));
        }
        if (raw.starts_with("\xEF\xBB\xBF")) raw.erase(0, 3);

        auto parsed = parseJson(raw);
        if (!parsed || !parsed->isObject()) {
            PluginCardManifestItem bad{};
            bad.id = dirId;
            bad.name = dirId;
            bad.enabled = false;
            bad.error = "manifest.json 格式无效";
            result.push_back(std::move(bad));
            continue;
        }
        auto item = PluginCardManifestItem::fromJson(*parsed);
        if (item.id != dirId || item.name.empty() || item.version.empty()) {
            item.id = dirId;
            if (item.name.empty()) item.name = dirId;
            item.enabled = false;
            item.error = "清单 ID/名称/版本校验失败";
        } else {
            item.enabled = pluginSettings.isEnabled(item.id, item.defaultEnabled);
        }
        result.push_back(std::move(item));
    }
    return result;
}

} // namespace dotisle::cc
