#include "multi_monitor.h"
#include "json_util.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>

namespace island::multi_monitor {

namespace {

constexpr std::size_t kMaxMonitorPolicies = 32;
constexpr std::size_t kMaxCardWhitelist = 32;
constexpr std::int32_t kMinOffset = -2000;
constexpr std::int32_t kMaxOffset = 2000;

void hashCombine(std::uint64_t& seed, std::uint64_t value) noexcept {
    seed ^= value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
}

void hashString(std::uint64_t& seed, std::string_view sv) noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : sv) {
        h ^= static_cast<std::uint64_t>(c);
        h *= 1099511628211ULL;
    }
    hashCombine(seed, h);
}

std::string sanitizeToken(std::string_view raw, std::size_t maxLen) {
    std::string out;
    out.reserve(std::min(raw.size(), maxLen));
    for (unsigned char c : raw) {
        if (out.size() >= maxLen) break;
        if (c < 0x20 || c == 0x7f) continue;
        out.push_back(static_cast<char>(c));
    }
    return out;
}

using island::json_util::JsonValue;

std::string jsonEscape(std::string_view s) {
    return island::json_util::escapeJsonString(s);
}

std::string serializePolicyJson(const MonitorIslandPolicy& p) {
    std::ostringstream oss;
    oss << "{\"monitorId\":" << jsonEscape(p.monitorId) << ",\"enabled\":" << (p.enabled ? "true" : "false")
        << ",\"anchor\":" << jsonEscape(toString(p.anchor)) << ",\"offsetX\":" << p.offsetX
        << ",\"offsetY\":" << p.offsetY << ",\"visibility\":" << jsonEscape(toString(p.visibility))
        << ",\"syncMode\":" << jsonEscape(toString(p.syncMode)) << ",\"cardWhitelist\":[";
    for (std::size_t i = 0; i < p.cardWhitelist.size(); ++i) {
        if (i > 0) oss << ',';
        oss << jsonEscape(p.cardWhitelist[i]);
    }
    oss << "]}";
    return oss.str();
}

} // namespace

std::string_view toString(MultiMonitorMode mode) noexcept {
    switch (mode) {
    case MultiMonitorMode::PrimaryOnly:
        return "PrimaryOnly";
    case MultiMonitorMode::FollowCursor:
        return "FollowCursor";
    case MultiMonitorMode::IndependentPerMonitor:
        return "IndependentPerMonitor";
    }
    return "PrimaryOnly";
}

MultiMonitorMode parseMultiMonitorMode(std::string_view text, MultiMonitorMode fallback) noexcept {
    if (text == "PrimaryOnly") return MultiMonitorMode::PrimaryOnly;
    if (text == "FollowCursor") return MultiMonitorMode::FollowCursor;
    if (text == "IndependentPerMonitor") return MultiMonitorMode::IndependentPerMonitor;
    return fallback;
}

std::string_view toString(IslandAnchor anchor) noexcept {
    switch (anchor) {
    case IslandAnchor::TopCenter:
        return "TopCenter";
    case IslandAnchor::TopLeft:
        return "TopLeft";
    case IslandAnchor::TopRight:
        return "TopRight";
    case IslandAnchor::LeftEdge:
        return "LeftEdge";
    case IslandAnchor::RightEdge:
        return "RightEdge";
    case IslandAnchor::Taskbar:
        return "Taskbar";
    }
    return "TopCenter";
}

IslandAnchor parseIslandAnchor(std::string_view text, IslandAnchor fallback) noexcept {
    if (text == "TopCenter") return IslandAnchor::TopCenter;
    if (text == "TopLeft") return IslandAnchor::TopLeft;
    if (text == "TopRight") return IslandAnchor::TopRight;
    if (text == "LeftEdge") return IslandAnchor::LeftEdge;
    if (text == "RightEdge") return IslandAnchor::RightEdge;
    if (text == "Taskbar") return IslandAnchor::Taskbar;
    return fallback;
}

std::string_view toString(VisibilityRule rule) noexcept {
    switch (rule) {
    case VisibilityRule::AlwaysShow:
        return "AlwaysShow";
    case VisibilityRule::HideOnFullscreen:
        return "HideOnFullscreen";
    case VisibilityRule::OnlyWhenActive:
        return "OnlyWhenActive";
    }
    return "HideOnFullscreen";
}

VisibilityRule parseVisibilityRule(std::string_view text, VisibilityRule fallback) noexcept {
    if (text == "AlwaysShow") return VisibilityRule::AlwaysShow;
    if (text == "HideOnFullscreen") return VisibilityRule::HideOnFullscreen;
    if (text == "OnlyWhenActive") return VisibilityRule::OnlyWhenActive;
    return fallback;
}

std::string_view toString(CardSyncMode mode) noexcept {
    switch (mode) {
    case CardSyncMode::MirrorPrimary:
        return "MirrorPrimary";
    case CardSyncMode::Independent:
        return "Independent";
    }
    return "MirrorPrimary";
}

CardSyncMode parseCardSyncMode(std::string_view text, CardSyncMode fallback) noexcept {
    if (text == "MirrorPrimary") return CardSyncMode::MirrorPrimary;
    if (text == "Independent") return CardSyncMode::Independent;
    return fallback;
}

std::string_view toString(InstanceAction action) noexcept {
    switch (action) {
    case InstanceAction::Create:
        return "Create";
    case InstanceAction::Update:
        return "Update";
    case InstanceAction::Hide:
        return "Hide";
    case InstanceAction::Show:
        return "Show";
    case InstanceAction::Destroy:
        return "Destroy";
    }
    return "Update";
}

void MonitorIslandPolicy::clamp() {
    monitorId = sanitizeToken(monitorId, 160);
    offsetX = std::clamp(offsetX, kMinOffset, kMaxOffset);
    offsetY = std::clamp(offsetY, kMinOffset, kMaxOffset);
    std::vector<std::string> cleaned;
    cleaned.reserve(std::min(cardWhitelist.size(), kMaxCardWhitelist));
    for (const auto& item : cardWhitelist) {
        if (cleaned.size() >= kMaxCardWhitelist) break;
        std::string token = sanitizeToken(item, 64);
        if (token.empty()) continue;
        if (std::ranges::find(cleaned, token) == cleaned.end()) {
            cleaned.push_back(std::move(token));
        }
    }
    cardWhitelist = std::move(cleaned);
}

const MonitorIslandPolicy* MultiMonitorConfig::findPolicy(std::string_view monitorId) const noexcept {
    for (const auto& p : monitors) {
        if (p.monitorId == monitorId) return &p;
    }
    return nullptr;
}

MonitorIslandPolicy MultiMonitorConfig::policyFor(std::string_view monitorId) const {
    if (const auto* found = findPolicy(monitorId)) return *found;
    MonitorIslandPolicy def{};
    def.monitorId = std::string(monitorId);
    return def;
}

void MultiMonitorConfig::upsertPolicy(MonitorIslandPolicy policy) {
    policy.clamp();
    if (policy.monitorId.empty()) return;
    for (auto& existing : monitors) {
        if (existing.monitorId == policy.monitorId) {
            existing = std::move(policy);
            return;
        }
    }
    if (monitors.size() < kMaxMonitorPolicies) {
        monitors.push_back(std::move(policy));
    }
}

void MultiMonitorConfig::clamp() {
    std::vector<MonitorIslandPolicy> deduped;
    deduped.reserve(std::min(monitors.size(), kMaxMonitorPolicies));
    for (auto& p : monitors) {
        p.clamp();
        if (p.monitorId.empty()) continue;
        auto it = std::ranges::find_if(deduped, [&](const auto& item) { return item.monitorId == p.monitorId; });
        if (it != deduped.end()) {
            *it = std::move(p);
        } else if (deduped.size() < kMaxMonitorPolicies) {
            deduped.push_back(std::move(p));
        }
    }
    monitors = std::move(deduped);
}

const MonitorIslandInstance* MonitorIslandPlan::findInstance(std::string_view monitorId) const noexcept {
    for (const auto& inst : instances) {
        if (inst.monitorId == monitorId) return &inst;
    }
    return nullptr;
}

std::size_t MonitorIslandPlan::visibleCount() const noexcept {
    std::size_t count = 0;
    for (const auto& inst : instances) {
        if (inst.visible) ++count;
    }
    return count;
}

std::string serializeConfigJson(const MultiMonitorConfig& config) {
    std::ostringstream oss;
    oss << "{\"mode\":" << jsonEscape(toString(config.mode)) << ",\"monitors\":[";
    for (std::size_t i = 0; i < config.monitors.size(); ++i) {
        if (i > 0) oss << ',';
        oss << serializePolicyJson(config.monitors[i]);
    }
    oss << "]}";
    return oss.str();
}

MultiMonitorConfig parseConfigJson(std::string_view jsonText, const MultiMonitorConfig& fallback) {
    JsonValue root;
    if (!island::json_util::parseJson(jsonText, root, {.maxDepth = 32}) || !root.isObject()) {
        return fallback;
    }
    MultiMonitorConfig out = fallback;
    if (const auto* m = root.find("mode"); m && m->isString()) {
        out.mode = parseMultiMonitorMode(m->strVal, out.mode);
    }
    if (const auto* arr = root.find("monitors"); arr && arr->isArray()) {
        out.monitors.clear();
        for (const auto& item : arr->arrVal) {
            if (!item.isObject()) continue;
            MonitorIslandPolicy p{};
            if (const auto* id = item.find("monitorId"); id && id->isString()) {
                p.monitorId = id->strVal;
            }
            if (p.monitorId.empty()) continue;
            if (const auto* en = item.find("enabled"); en && en->isBool()) {
                p.enabled = en->boolVal;
            }
            if (const auto* an = item.find("anchor"); an && an->isString()) {
                p.anchor = parseIslandAnchor(an->strVal, p.anchor);
            }
            if (const auto* ox = item.find("offsetX"); ox && ox->isNumber()) {
                p.offsetX = static_cast<std::int32_t>(std::llround(ox->numVal));
            }
            if (const auto* oy = item.find("offsetY"); oy && oy->isNumber()) {
                p.offsetY = static_cast<std::int32_t>(std::llround(oy->numVal));
            }
            if (const auto* vis = item.find("visibility"); vis && vis->isString()) {
                p.visibility = parseVisibilityRule(vis->strVal, p.visibility);
            }
            if (const auto* sm = item.find("syncMode"); sm && sm->isString()) {
                p.syncMode = parseCardSyncMode(sm->strVal, p.syncMode);
            }
            if (const auto* wl = item.find("cardWhitelist"); wl && wl->isArray()) {
                for (const auto& entry : wl->arrVal) {
                    if (entry.isString()) {
                        p.cardWhitelist.push_back(entry.strVal);
                    }
                }
            }
            out.upsertPolicy(std::move(p));
        }
    }
    out.clamp();
    return out;
}

std::string serializePlanJson(const MonitorIslandPlan& plan, const MultiMonitorConfig& config) {
    std::ostringstream oss;
    oss << "{\"mode\":" << jsonEscape(toString(plan.mode))
        << ",\"primaryMonitorId\":" << jsonEscape(plan.primaryMonitorId)
        << ",\"activeMonitorId\":" << jsonEscape(plan.activeMonitorId) << ",\"revision\":" << plan.revision
        << ",\"monitors\":[";
    for (std::size_t i = 0; i < config.monitors.size(); ++i) {
        if (i > 0) oss << ',';
        oss << serializePolicyJson(config.monitors[i]);
    }
    oss << "],\"instances\":[";
    for (std::size_t i = 0; i < plan.instances.size(); ++i) {
        if (i > 0) oss << ',';
        const auto& inst = plan.instances[i];
        oss << "{\"monitorId\":" << jsonEscape(inst.monitorId) << ",\"deviceName\":" << jsonEscape(inst.deviceName)
            << ",\"friendlyName\":" << jsonEscape(inst.friendlyName)
            << ",\"primary\":" << (inst.primary ? "true" : "false")
            << ",\"visible\":" << (inst.visible ? "true" : "false")
            << ",\"hiddenByFullscreen\":" << (inst.hiddenByFullscreen ? "true" : "false")
            << ",\"hiddenByInactive\":" << (inst.hiddenByInactive ? "true" : "false") << ",\"dpi\":" << inst.dpi
            << ",\"anchor\":" << jsonEscape(toString(inst.anchor)) << ",\"offsetX\":" << inst.offsetX
            << ",\"offsetY\":" << inst.offsetY << ",\"visibility\":" << jsonEscape(toString(inst.visibility))
            << ",\"syncMode\":" << jsonEscape(toString(inst.syncMode))
            << ",\"workArea\":{\"left\":" << inst.workArea.left << ",\"top\":" << inst.workArea.top
            << ",\"right\":" << inst.workArea.right << ",\"bottom\":" << inst.workArea.bottom << "}}";
    }
    oss << "]}";
    return oss.str();
}

std::uint64_t MultiMonitorCoordinator::computeGeometryHash(const MonitorIslandInstance& inst) noexcept {
    std::uint64_t h = 0x517cc1b727220a95ULL;
    hashCombine(h, static_cast<std::uint64_t>(inst.workArea.left));
    hashCombine(h, static_cast<std::uint64_t>(inst.workArea.top));
    hashCombine(h, static_cast<std::uint64_t>(inst.workArea.right));
    hashCombine(h, static_cast<std::uint64_t>(inst.workArea.bottom));
    hashCombine(h, static_cast<std::uint64_t>(inst.dpi));
    hashCombine(h, static_cast<std::uint64_t>(inst.anchor));
    hashCombine(h, static_cast<std::uint64_t>(inst.offsetX));
    hashCombine(h, static_cast<std::uint64_t>(inst.offsetY));
    hashCombine(h, static_cast<std::uint64_t>(inst.visibility));
    hashCombine(h, static_cast<std::uint64_t>(inst.syncMode));
    hashCombine(h, inst.primary ? 1ULL : 0ULL);
    for (const auto& card : inst.cardWhitelist) {
        hashString(h, card);
    }
    return h;
}

MonitorIslandPlan MultiMonitorCoordinator::setConfig(MultiMonitorConfig config) {
    config.clamp();
    config_ = std::move(config);
    return recompute();
}

MonitorIslandPlan MultiMonitorCoordinator::setMode(MultiMonitorMode mode) {
    config_.mode = mode;
    return recompute();
}

MonitorIslandPlan MultiMonitorCoordinator::upsertPolicy(MonitorIslandPolicy policy) {
    config_.upsertPolicy(std::move(policy));
    return recompute();
}

MonitorIslandPlan MultiMonitorCoordinator::updateTopology(std::vector<MonitorDescriptor> monitors) {
    // Filter invalid / empty monitor entries and deduplicate deterministically.
    std::vector<MonitorDescriptor> cleaned;
    cleaned.reserve(monitors.size());
    for (auto& m : monitors) {
        m.monitorId = sanitizeToken(m.monitorId, 160);
        if (m.monitorId.empty()) {
            m.monitorId = sanitizeToken(m.deviceName, 160);
        }
        if (m.monitorId.empty()) continue;
        if (!m.workArea.valid() && m.bounds.valid()) {
            m.workArea = m.bounds;
        }
        if (m.dpi == 0) m.dpi = 96;
        auto it =
            std::ranges::find_if(cleaned, [&](const auto& existing) { return existing.monitorId == m.monitorId; });
        if (it == cleaned.end()) {
            cleaned.push_back(std::move(m));
        } else {
            *it = std::move(m);
        }
    }
    // Primary monitor first, then deterministic sort by monitorId.
    std::ranges::sort(cleaned, [](const MonitorDescriptor& a, const MonitorDescriptor& b) {
        if (a.primary != b.primary) return a.primary;
        return a.monitorId < b.monitorId;
    });
    // Ensure at least one primary if non-empty.
    if (!cleaned.empty() && !cleaned.front().primary) {
        cleaned.front().primary = true;
    }
    topology_ = std::move(cleaned);
    return recompute();
}

MonitorIslandPlan MultiMonitorCoordinator::recompute() {
    MonitorIslandPlan next{};
    next.mode = config_.mode;

    if (!topology_.empty()) {
        next.primaryMonitorId = topology_.front().monitorId;
        for (const auto& m : topology_) {
            if (m.primary) {
                next.primaryMonitorId = m.monitorId;
                break;
            }
        }
        next.activeMonitorId = next.primaryMonitorId;
        for (const auto& m : topology_) {
            if (m.focused) {
                next.activeMonitorId = m.monitorId;
                break;
            }
        }
    }

    auto makeInstance = [&](const MonitorDescriptor& m) -> MonitorIslandInstance {
        const auto policy = config_.policyFor(m.monitorId);
        MonitorIslandInstance inst{};
        inst.monitorId = m.monitorId;
        inst.deviceName = m.deviceName;
        inst.friendlyName = m.friendlyName;
        inst.primary = m.primary;
        inst.bounds = m.bounds;
        inst.workArea = m.workArea;
        inst.dpi = m.dpi;
        inst.anchor = policy.anchor;
        inst.offsetX = policy.offsetX;
        inst.offsetY = policy.offsetY;
        inst.visibility = policy.visibility;
        inst.syncMode = policy.syncMode;
        inst.cardWhitelist = policy.cardWhitelist;

        const bool isActive = (m.monitorId == next.activeMonitorId);
        inst.hiddenByFullscreen = (policy.visibility == VisibilityRule::HideOnFullscreen && m.fullscreenActive);
        inst.hiddenByInactive = (policy.visibility == VisibilityRule::OnlyWhenActive && !isActive);
        inst.visible = !inst.hiddenByFullscreen && !inst.hiddenByInactive;
        inst.geometryHash = computeGeometryHash(inst);
        return inst;
    };

    if (!topology_.empty()) {
        if (config_.mode == MultiMonitorMode::PrimaryOnly) {
            for (const auto& m : topology_) {
                if (m.monitorId == next.primaryMonitorId) {
                    const auto policy = config_.policyFor(m.monitorId);
                    if (policy.enabled) {
                        next.instances.push_back(makeInstance(m));
                    }
                    break;
                }
            }
        } else if (config_.mode == MultiMonitorMode::FollowCursor) {
            const std::string& targetId = !next.activeMonitorId.empty() ? next.activeMonitorId : next.primaryMonitorId;
            for (const auto& m : topology_) {
                if (m.monitorId == targetId) {
                    const auto policy = config_.policyFor(m.monitorId);
                    if (policy.enabled) {
                        next.instances.push_back(makeInstance(m));
                    }
                    break;
                }
            }
        } else {
            // IndependentPerMonitor: each enabled monitor receives its own instance.
            for (const auto& m : topology_) {
                const auto policy = config_.policyFor(m.monitorId);
                if (!policy.enabled) continue;
                next.instances.push_back(makeInstance(m));
            }
        }
    }

    // Compute deterministic diff against lastPlan_.
    std::map<std::string, const MonitorIslandInstance*> prevMap;
    for (const auto& inst : lastPlan_.instances) {
        prevMap.emplace(inst.monitorId, &inst);
    }
    std::map<std::string, const MonitorIslandInstance*> nextMap;
    for (const auto& inst : next.instances) {
        nextMap.emplace(inst.monitorId, &inst);
    }

    // 1. Destroy instances no longer present (avoid ghost windows on unplug or mode downgrade).
    for (const auto& [id, prevInst] : prevMap) {
        if (!nextMap.contains(id)) {
            next.deltas.push_back(InstanceDelta{
                .action = InstanceAction::Destroy,
                .monitorId = id,
                .instance = *prevInst,
            });
        }
    }

    // 2. Create / Update / Hide / Show for current instances in deterministic order.
    for (const auto& inst : next.instances) {
        auto it = prevMap.find(inst.monitorId);
        if (it == prevMap.end()) {
            next.deltas.push_back(InstanceDelta{
                .action = InstanceAction::Create,
                .monitorId = inst.monitorId,
                .instance = inst,
            });
            if (!inst.visible) {
                next.deltas.push_back(InstanceDelta{
                    .action = InstanceAction::Hide,
                    .monitorId = inst.monitorId,
                    .instance = inst,
                });
            }
        } else {
            const auto& prev = *it->second;
            if (prev.geometryHash != inst.geometryHash || prev.deviceName != inst.deviceName ||
                prev.friendlyName != inst.friendlyName) {
                next.deltas.push_back(InstanceDelta{
                    .action = InstanceAction::Update,
                    .monitorId = inst.monitorId,
                    .instance = inst,
                });
            }
            if (prev.visible && !inst.visible) {
                next.deltas.push_back(InstanceDelta{
                    .action = InstanceAction::Hide,
                    .monitorId = inst.monitorId,
                    .instance = inst,
                });
            } else if (!prev.visible && inst.visible) {
                next.deltas.push_back(InstanceDelta{
                    .action = InstanceAction::Show,
                    .monitorId = inst.monitorId,
                    .instance = inst,
                });
            }
        }
    }

    if (!next.deltas.empty() || next.mode != lastPlan_.mode || next.primaryMonitorId != lastPlan_.primaryMonitorId ||
        next.activeMonitorId != lastPlan_.activeMonitorId) {
        ++revision_;
    }
    next.revision = revision_;
    lastPlan_ = next;
    return next;
}

std::string MultiMonitorCoordinator::resolveTargetMonitorId(std::string_view preferredId) const {
    if (config_.mode == MultiMonitorMode::FollowCursor && !lastPlan_.activeMonitorId.empty()) {
        return lastPlan_.activeMonitorId;
    }
    if (config_.mode == MultiMonitorMode::PrimaryOnly && !lastPlan_.primaryMonitorId.empty()) {
        return lastPlan_.primaryMonitorId;
    }
    if (!preferredId.empty()) {
        for (const auto& inst : lastPlan_.instances) {
            if (inst.monitorId == preferredId && inst.visible) return inst.monitorId;
        }
    }
    if (!lastPlan_.activeMonitorId.empty()) {
        if (const auto* active = lastPlan_.findInstance(lastPlan_.activeMonitorId); active && active->visible) {
            return active->monitorId;
        }
    }
    for (const auto& inst : lastPlan_.instances) {
        if (inst.visible) return inst.monitorId;
    }
    return lastPlan_.primaryMonitorId;
}

} // namespace island::multi_monitor
