#pragma once

#include "cc/icons.h"
#include "cc/state.h"
#include "cc/theme.h"

#include <string>
#include <vector>

namespace dotisle::cc {

struct Rect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;

    [[nodiscard]] float right() const noexcept { return x + w; }
    [[nodiscard]] float bottom() const noexcept { return y + h; }
    [[nodiscard]] bool contains(float px, float py) const noexcept {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

enum class SegmentPosition {
    Standalone,
    First,
    Middle,
    Last,
};

enum class LayoutItemKind {
    BrandHeader,
    NavSectionLabel,
    NavItem,
    FooterCard,
    ThemeSegment,
    PageHeader,
    GlobalStatusBanner,
    HeroPreviewCard,
    HeroActionButton,
    BentoCard,
    QuickToggleTile,
    StatusMiniCard,
    ThickSlider,
    JumpCard,
    CompactPreviewStrip,
    SegmentedControl,
    SwitchRow,
    MaterialCard,
    RoadmapCard,
    ActiveWidgetCard,
    WidgetIconButton,
    FilterChip,
    WidgetGalleryCard,
    AppearanceHeroCard,
    ColorSwatch,
    FontOptionCard,
    TypographyPreviewCard,
    QuotaSourceRow,
    InboxMessageRow,
    SystemHeroCard,
    HotkeyRow,
    UpdateStatusCard,
    AboutCard,
    SponsorCard,
    TextInput,
    SplitButton,
    CircularProgressRing,
};

struct LayoutItem {
    std::string id;
    LayoutItemKind kind = LayoutItemKind::BentoCard;
    Rect rect{};
    float radius = 0.0f;
    bool scrollable = true;
    bool interactive = false;

    std::string title;
    std::string subtitle;
    std::string badge;
    std::string valueText;
    IconId icon = IconId::Overview;

    bool active = false;
    bool danger = false;
    float value = 0.0f;
    float minValue = 0.0f;
    float maxValue = 100.0f;
    int selectedIndex = 0;
    std::vector<std::string> options;
    std::vector<std::string> sponsorNames;
    std::string materialId;
    std::string widgetId;
    std::string widgetKind;
    WidgetPreviewArchetype archetype = WidgetPreviewArchetype::QuickMatrix;
    std::string colorHex;
    std::string fontFamily;
    std::string placeholder;
    bool password = false;
    std::size_t cursorByte = 0;
    bool textSelected = false;
    SegmentPosition segmentPosition = SegmentPosition::Standalone;
    std::string splitSecondaryId;
    IconId splitSecondaryIcon = IconId::ChevronDown;
    bool tabularNumerals = false;
};

struct LayoutTree {
    float viewportWidth = 1200.0f;
    float viewportHeight = 780.0f;
    Rect navRailRect{};
    Rect contentViewportRect{};
    float contentTotalHeight = 0.0f;
    bool twoColumnBento = true;
    std::vector<LayoutItem> items;

    [[nodiscard]] const LayoutItem* findById(std::string_view id) const noexcept {
        for (const auto& item : items) {
            if (item.id == id) return &item;
        }
        return nullptr;
    }
};

struct ScrollbarGeometry {
    bool visible = false;
    Rect trackRect{};
    Rect hitTrackRect{};
    Rect thumbRect{};
};

// Computes the entire Control Center layout using real Meta Yoga (yogacore).
[[nodiscard]] LayoutTree computeLayout(const ControlCenterState& state, const ThemeTokens& theme);

// Computes COUI overlay scrollbar track & thumb geometry coordinated with CouiOverscroll.
[[nodiscard]] ScrollbarGeometry computeScrollbarGeometry(const LayoutTree& tree, const ControlCenterState& state,
                                                         float overscrollOffset = 0.0f,
                                                         float visualWidth = 4.0f) noexcept;

} // namespace dotisle::cc
