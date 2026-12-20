#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace island {

// Context describing which activity sources actually hold live, displayable content
// for the detached secondary satellite pill.
struct SatelliteEligibilityContext {
    bool musicActive = false;
    bool hasTodos = false;
    unsigned unreadNotifications = 0;
    int quotaPercent = -1;
    unsigned aiSessionActiveCount = 0;
    unsigned imUnreadCount = 0;
    std::size_t shelfItemCount = 0;
    bool calendarReminderActive = false;
    bool practiceActive = false;
};

// Returns true iff a component id represents a real, active secondary task that is
// allowed to appear in the detached satellite pill. Idle/unconfigured/passive sources
// (such as "resident" clock or on-demand "clipboard") are never eligible.
[[nodiscard]] inline bool isEligibleSatelliteComponent(std::wstring_view id,
                                                       const SatelliteEligibilityContext& ctx) noexcept {
    if (id.empty()) return false;
    if (id == L"resident" || id == L"clipboard") return false;
    if (id == L"music") return ctx.musicActive;
    if (id.starts_with(L"timer:")) return true;
    if (id == L"todos") return ctx.hasTodos;
    if (id == L"inbox") return ctx.unreadNotifications > 0;
    if (id == L"quota") return ctx.quotaPercent >= 0;
    if (id == L"aiSession") return ctx.aiSessionActiveCount > 0;
    if (id == L"im") return ctx.imUnreadCount > 0;
    if (id == L"shelf") return ctx.shelfItemCount > 0;
    if (id == L"calendar:reminder") return ctx.calendarReminderActive;
    if (id.starts_with(L"practice:")) return ctx.practiceActive;
    if (id.starts_with(L"plugin:") || id.starts_with(L"api:") || id.starts_with(L"pcard:")) return true;
    return false;
}

// Selects the next eligible secondary component after `selected` in `components`
// (wrapping around). Returns an empty string if no real secondary activity qualifies.
[[nodiscard]] inline std::wstring selectSatelliteSecondary(const std::vector<std::wstring>& components,
                                                           std::wstring_view selected,
                                                           const SatelliteEligibilityContext& ctx) {
    if (components.size() <= 1) return {};
    std::size_t startIdx = 0;
    bool foundSelected = false;
    for (std::size_t i = 0; i < components.size(); ++i) {
        if (components[i] == selected) {
            startIdx = i;
            foundSelected = true;
            break;
        }
    }
    const std::size_t n = components.size();
    for (std::size_t offset = 1; offset < n; ++offset) {
        const std::size_t idx = foundSelected ? ((startIdx + offset) % n) : (offset - 1);
        const auto& candidate = components[idx];
        if (candidate == selected) continue;
        if (isEligibleSatelliteComponent(candidate, ctx)) {
            return candidate;
        }
    }
    return {};
}

// Final render-side guard: ensures the detached satellite pill is never drawn as an
// empty shell when `secondary` lacks displayable content.
[[nodiscard]] inline bool hasValidSatelliteContent(std::wstring_view secondary, std::wstring_view satelliteLabel,
                                                   int satellitePercent, int residentQuotaPct) noexcept {
    if (secondary.empty() || secondary == L"resident" || secondary == L"clipboard") {
        return false;
    }
    if (secondary == L"music" || secondary.starts_with(L"timer:") || secondary.starts_with(L"practice:")) {
        return true;
    }
    if (secondary == L"quota") {
        return residentQuotaPct >= 0 || satellitePercent >= 0 || !satelliteLabel.empty();
    }
    return !satelliteLabel.empty() || satellitePercent >= 0;
}

} // namespace island
