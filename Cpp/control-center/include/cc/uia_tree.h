#pragma once

#include "cc/layout.h"
#include "cc/state.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dotisle::cc {

enum class UiaRole {
    Window,
    Button,
    CheckBox,
    Switch,
    Slider,
    Tab,
    TabItem,
    Text,
    Edit,
    Group,
    StatusBar,
};

enum class UiaToggleState {
    Off = 0,
    On = 1,
    Indeterminate = 2,
};

enum class UiaLiveSetting {
    Off = 0,
    Polite = 1,
    Assertive = 2,
};

inline constexpr std::uint32_t kUiaPatternNone = 0u;
inline constexpr std::uint32_t kUiaPatternInvoke = 1u << 0;
inline constexpr std::uint32_t kUiaPatternToggle = 1u << 1;
inline constexpr std::uint32_t kUiaPatternRangeValue = 1u << 2;
inline constexpr std::uint32_t kUiaPatternValue = 1u << 3;

struct UiaControlNode {
    std::int32_t runtimeId = 0;
    std::string id;
    std::string name;
    std::string helpText;
    UiaRole role = UiaRole::Group;
    std::string value;
    UiaToggleState toggleState = UiaToggleState::Off;
    bool isFocused = false;
    bool isEnabled = true;
    bool isFocusable = false;
    bool isOffscreen = false;
    bool isPassword = false;
    bool isLiveRegion = false;
    UiaLiveSetting liveSetting = UiaLiveSetting::Off;
    std::uint32_t patterns = kUiaPatternNone;
    double rangeValue = 0.0;
    double rangeMin = 0.0;
    double rangeMax = 100.0;
    double rangeStep = 1.0;
    Rect bounds{};
    bool scrollable = true;
};

struct UiaTreeSnapshot {
    std::string rootName;
    Rect rootBounds{};
    Rect contentViewportRect{};
    std::string focusedId;
    std::string systemStatusBanner;
    bool systemStatusAssertive = false;
    std::string hotkeyConflictMessage;
    std::string updateStatusSummary;
    bool updateStatusAssertive = false;
    std::vector<UiaControlNode> nodes;
};

struct UiaLiveAnnouncement {
    std::string channel;
    std::string text;
    std::string sourceNodeId;
    bool assertive = false;
};

// Returns a stable human-readable identifier for a UIA role (useful for diagnostics and tests).
[[nodiscard]] std::string_view uiaRoleName(UiaRole role) noexcept;

// Computes a stable positive 31-bit runtime ID from a control ID string.
[[nodiscard]] std::int32_t computeUiaRuntimeId(std::string_view id) noexcept;

// Formats a concise live-region summary for the software updater state (empty when idle).
[[nodiscard]] std::string formatUpdateLiveSummary(const SoftwareUpdateState& update);

// Returns true when UIA snapshot construction/sync should run (active client or forced initial WM_GETOBJECT sync).
[[nodiscard]] inline constexpr bool shouldSyncUiaSnapshot(bool force, bool hasActiveClient) noexcept {
    return force || hasActiveClient;
}

// Extracts an accessible UIA snapshot from the current Yoga LayoutTree and ControlCenterState.
[[nodiscard]] UiaTreeSnapshot buildUiaTreeSnapshot(const LayoutTree& layout, const ControlCenterState& state);

// Looks up a node in the snapshot by its AutomationId (`LayoutItem::id`).
[[nodiscard]] const UiaControlNode* findUiaNodeById(const UiaTreeSnapshot& snapshot, std::string_view id) noexcept;

// Finds the currently focused node in the snapshot (matches `snapshot.focusedId`).
[[nodiscard]] const UiaControlNode* findFocusedUiaNode(const UiaTreeSnapshot& snapshot) noexcept;

// Performs reverse-order DIP hit testing against visible accessible nodes.
[[nodiscard]] const UiaControlNode* hitTestUiaNode(const UiaTreeSnapshot& snapshot, float x, float y) noexcept;

// Compares two consecutive snapshots and returns live-region announcements for changed status messages.
[[nodiscard]] std::vector<UiaLiveAnnouncement> diffLiveRegionAnnouncements(const UiaTreeSnapshot& previous,
                                                                           const UiaTreeSnapshot& current);

// Stateful tracker that deduplicates consecutive identical live-region messages per channel.
class UiaLiveRegionTracker {
public:
    [[nodiscard]] std::vector<UiaLiveAnnouncement> update(const UiaTreeSnapshot& current);
    void reset() noexcept;

private:
    bool initialized_ = false;
    std::string lastSystemStatus_;
    std::string lastHotkeyConflict_;
    std::string lastUpdateSummary_;
};

} // namespace dotisle::cc
