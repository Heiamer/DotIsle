#include "cc/layout.h"

#include "test_check.h"
#include <cmath>
#include <iostream>

namespace {

bool rectsOverlap(const dotisle::cc::Rect& a, const dotisle::cc::Rect& b) {
    constexpr float eps = 0.5f;
    return (a.x + eps < b.right()) && (a.right() - eps > b.x) &&
           (a.y + eps < b.bottom()) && (a.bottom() - eps > b.y);
}

} // namespace

int main() {
    using namespace dotisle::cc;

    const auto theme = makeTheme(ThemeMode::Light);

    // 1. Desktop wide viewport (1200x780) Overview: 2-column Bento grid, 224px nav rail
    {
        ControlCenterState st{};
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 780.0f;
        st.activePage = PageId::Overview;

        const auto tree = computeLayout(st, theme);
        CC_CHECK(tree.twoColumnBento);
        CC_CHECK(std::abs(tree.navRailRect.w - 224.0f) < 0.5f);
        CC_CHECK(std::abs(tree.contentViewportRect.x - 224.0f) < 0.5f);

        const auto* hero = tree.findById("hero_preview");
        const auto* toggles = tree.findById("card_quick_toggles");
        const auto* params = tree.findById("card_quick_params");
        CC_CHECK(hero && toggles && params);

        // Hero spans full content inner width and sits above the 2-column Bento cards
        CC_CHECK(hero->rect.w > 900.0f);
        CC_CHECK(toggles->rect.y >= hero->rect.bottom() + 14.0f);
        // 2-column Bento: toggles on left, params on right, zero overlap!
        CC_CHECK(params->rect.x >= toggles->rect.right() + 14.0f);
        CC_CHECK(!rectsOverlap(toggles->rect, params->rect));

        // 2x2 quick toggle tiles inside toggles card: zero overlap
        const auto* t1 = tree.findById("tile_island_visible");
        const auto* t2 = tree.findById("tile_always_on_top");
        const auto* t3 = tree.findById("tile_hide_fullscreen");
        const auto* t4 = tree.findById("tile_animation");
        CC_CHECK(t1 && t2 && t3 && t4);
        CC_CHECK(!rectsOverlap(t1->rect, t2->rect));
        CC_CHECK(!rectsOverlap(t1->rect, t3->rect));
        CC_CHECK(!rectsOverlap(t2->rect, t4->rect));
        CC_CHECK(!rectsOverlap(t3->rect, t4->rect));
        CC_CHECK(t1->rect.x >= toggles->rect.x && t2->rect.right() <= toggles->rect.right());
    }

    // 2. Narrow viewport (820x640) collapses gracefully to 1 column with zero overlap
    {
        ControlCenterState st{};
        st.viewportWidth = 820.0f;
        st.viewportHeight = 640.0f;
        st.activePage = PageId::Overview;

        const auto tree = computeLayout(st, theme);
        CC_CHECK(!tree.twoColumnBento);
        const auto* toggles = tree.findById("card_quick_toggles");
        const auto* params = tree.findById("card_quick_params");
        CC_CHECK(toggles && params);
        CC_CHECK(params->rect.y >= toggles->rect.bottom() + 10.0f);
        CC_CHECK(!rectsOverlap(toggles->rect, params->rect));
    }

    // 3. Core Island Settings page: 2-column Bento + compact preview strip + material cards
    {
        ControlCenterState st{};
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 780.0f;
        st.activePage = PageId::IslandCore;

        const auto tree = computeLayout(st, theme);
        const auto* strip = tree.findById("compact_preview_strip");
        const auto* dockCard = tree.findById("card_dock_interaction");
        const auto* dimCard = tree.findById("card_dimensions");
        const auto* matCard = tree.findById("card_lyrics_material");
        const auto* m1 = tree.findById("mat_smoked");
        const auto* m2 = tree.findById("mat_light");
        const auto* m3 = tree.findById("mat_acrylic");
        CC_CHECK(strip && dockCard && dimCard && matCard && m1 && m2 && m3);
        CC_CHECK(!rectsOverlap(dockCard->rect, dimCard->rect));
        CC_CHECK(matCard->rect.y >= std::max(dockCard->rect.bottom(), dimCard->rect.bottom()) + 12.0f);
        CC_CHECK(!rectsOverlap(m1->rect, m2->rect));
        CC_CHECK(!rectsOverlap(m2->rect, m3->rect));
    }

    // 4. Phase 2-5 placeholder pages render structured roadmap cards
    for (PageId page : {PageId::Widgets, PageId::Appearance, PageId::Integrations, PageId::System}) {
        ControlCenterState st{};
        st.activePage = page;
        const auto tree = computeLayout(st, theme);
        const auto* r1 = tree.findById("roadmap_primary");
        const auto* r2 = tree.findById("roadmap_compat");
        CC_CHECK(r1 && r2);
        CC_CHECK(!rectsOverlap(r1->rect, r2->rect));
    }

    std::cout << "layout_test PASSED\n";
    return 0;
}
