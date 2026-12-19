#include "cc/controller.h"
#include "cc/icons.h"
#include "cc/layout.h"
#include "cc/m3e_primitives.h"
#include "cc/preview_svg.h"
#include "cc/theme.h"
#include "cc/uia_tree.h"

#include "test_check.h"
#include <cmath>
#include <iostream>
#include <string>

int main() {
    using namespace dotisle::cc;

    // 1. Segmented list tile corner radii (First / Middle / Last / Standalone)
    {
        const auto first = segmentedTileCorners(SegmentPosition::First, 16.0f, 6.0f);
        CC_CHECK(first.tl == 16.0f && first.tr == 16.0f && first.br == 6.0f && first.bl == 6.0f);
        CC_CHECK(!first.isUniform());

        const auto mid = segmentedTileCorners(SegmentPosition::Middle, 16.0f, 6.0f);
        CC_CHECK(mid.tl == 6.0f && mid.tr == 6.0f && mid.br == 6.0f && mid.bl == 6.0f);
        CC_CHECK(mid.isUniform());

        const auto last = segmentedTileCorners(SegmentPosition::Last, 16.0f, 6.0f);
        CC_CHECK(last.tl == 6.0f && last.tr == 6.0f && last.br == 16.0f && last.bl == 16.0f);

        const auto single = segmentedTileCorners(SegmentPosition::Standalone, 16.0f, 6.0f);
        CC_CHECK(single.tl == 16.0f && single.tr == 16.0f && single.br == 16.0f && single.bl == 16.0f);

        // Clamping respects min(w, h) / 2
        const auto clamped = CornerRadii::uniform(9999.0f).clamped(120.0f, 36.0f);
        CC_CHECK(std::abs(clamped.tl - 18.0f) < 0.001f);
        CC_CHECK(std::abs(clamped.br - 18.0f) < 0.001f);
    }

    // 2. COUI 17 CouiSwitch geometry (44x24px track, 18px pure white thumb, zero checkmark/halo)
    {
        const Rect row{100.0f, 200.0f, 360.0f, 52.0f};
        const auto onGeo = computeCouiSwitchGeometry(row, true, false);
        const auto offGeo = computeCouiSwitchGeometry(row, false, false);
        const auto offHoverGeo = computeCouiSwitchGeometry(row, false, true);

        CC_CHECK(std::abs(onGeo.track.w - 44.0f) < 0.01f);
        CC_CHECK(std::abs(onGeo.track.h - 24.0f) < 0.01f);
        CC_CHECK(std::abs(onGeo.trackRadius - 12.0f) < 0.01f);
        CC_CHECK(std::abs(onGeo.thumbRadius - 9.0f) < 0.01f);
        CC_CHECK(std::abs(offGeo.thumbRadius - 9.0f) < 0.01f);
        CC_CHECK(!onGeo.drawCheckmark);
        CC_CHECK(!offGeo.drawCheckmark);
        CC_CHECK(onGeo.thumbCenterX > offGeo.thumbCenterX);
        CC_CHECK(std::abs(offHoverGeo.thumbRadius - offGeo.thumbRadius) < 0.01f);
    }

    // 3. COUI 17 COUISeekBar geometry (18px thick capsule track, continuous fill, 13.6px embedded thumb)
    {
        const Rect slider{40.0f, 100.0f, 320.0f, 58.0f};
        const auto mid = computeCouiSeekBarGeometry(slider, 50.0f, 0.0f, 100.0f);
        CC_CHECK(std::abs(mid.trackRect.h - 18.0f) < 0.001f);
        CC_CHECK(std::abs(mid.trackRadius - 9.0f) < 0.001f);
        CC_CHECK(std::abs(mid.thumbRadius - 6.8f) < 0.01f);
        CC_CHECK(mid.hasActiveFill);
        CC_CHECK(mid.activeFillRect.h == mid.trackRect.h);
        CC_CHECK(mid.activeFillRect.w >= mid.trackRect.h);
        CC_CHECK(mid.thumbCenterX >= mid.trackRect.x + mid.trackRadius);
        CC_CHECK(mid.thumbCenterX <= mid.trackRect.right() - mid.trackRadius);
        CC_CHECK(!mid.showStopIndicator);
        CC_CHECK(mid.valueBadge.w >= 40.0f && mid.valueBadge.h >= 18.0f);

        const auto full = computeCouiSeekBarGeometry(slider, 100.0f, 0.0f, 100.0f);
        CC_CHECK(full.hasActiveFill);
        CC_CHECK(std::abs(full.activeFillRect.w - full.trackRect.w) < 0.01f);
        CC_CHECK(!full.showStopIndicator);

        const auto zero = computeCouiSeekBarGeometry(slider, 0.0f, 0.0f, 100.0f);
        CC_CHECK(zero.hasActiveFill);
        CC_CHECK(std::abs(zero.activeFillRect.w - zero.trackRect.h) < 0.01f);
        CC_CHECK(!zero.showStopIndicator);
    }

    // 3b. COUI 17 16px-inset 1px divider & clean press overlay (zero Material Ripple)
    {
        CC_CHECK(!kEnableMaterialRipple);
        CC_CHECK(computeCouiPressOverlayAlpha(ThemeMode::Light, false) == 0.0f);
        CC_CHECK(std::abs(computeCouiPressOverlayAlpha(ThemeMode::Light, true) - 0.06f) < 0.001f);
        CC_CHECK(std::abs(computeCouiPressOverlayAlpha(ThemeMode::Dark, true) - 0.08f) < 0.001f);

        const Rect row{20.0f, 100.0f, 400.0f, 54.0f};
        const auto dFirst = computeCouiRowDivider(row, SegmentPosition::First, 16.0f);
        const auto dMid = computeCouiRowDivider(row, SegmentPosition::Middle, 16.0f);
        const auto dLast = computeCouiRowDivider(row, SegmentPosition::Last, 16.0f);
        const auto dSingle = computeCouiRowDivider(row, SegmentPosition::Standalone, 16.0f);

        CC_CHECK(dFirst.visible && dMid.visible);
        CC_CHECK(!dLast.visible && !dSingle.visible);
        CC_CHECK(std::abs(dFirst.x1 - (row.x + 16.0f)) < 0.01f);
        CC_CHECK(std::abs(dFirst.x2 - (row.right() - 16.0f)) < 0.01f);
        CC_CHECK(std::abs(dFirst.thickness - 1.0f) < 0.01f);
    }

    // 4. Connected Button Group geometry & hit-testing
    {
        const Rect group{20.0f, 80.0f, 300.0f, 36.0f};
        const auto s0 = computeConnectedSegmentMetrics(group, 0, 3);
        const auto s1 = computeConnectedSegmentMetrics(group, 1, 3);
        const auto s2 = computeConnectedSegmentMetrics(group, 2, 3);

        CC_CHECK(s0.corners.tl == 18.0f && s0.corners.bl == 18.0f);
        CC_CHECK(s0.corners.tr == 6.0f && s0.corners.br == 6.0f);
        CC_CHECK(s1.corners.isUniform() && s1.corners.tl == 6.0f);
        CC_CHECK(s2.corners.tr == 18.0f && s2.corners.br == 18.0f);
        CC_CHECK(s2.corners.tl == 6.0f && s2.corners.bl == 6.0f);
        CC_CHECK(std::abs((s1.rect.x - s0.rect.right()) - 3.0f) < 0.01f);
        CC_CHECK(std::abs((s2.rect.x - s1.rect.right()) - 3.0f) < 0.01f);

        CC_CHECK(connectedSegmentIndexAtX(group, 3, group.x + 10.0f) == 0);
        CC_CHECK(connectedSegmentIndexAtX(group, 3, group.x + 150.0f) == 1);
        CC_CHECK(connectedSegmentIndexAtX(group, 3, group.right() - 10.0f) == 2);
    }

    // 5. Split Button geometry & hit-testing (Primary vs Secondary vs None)
    {
        const Rect btn{100.0f, 50.0f, 180.0f, 40.0f};
        const auto geo = computeSplitButtonGeometry(btn);
        CC_CHECK(geo.primaryCorners.tl == 20.0f && geo.primaryCorners.bl == 20.0f);
        CC_CHECK(geo.primaryCorners.tr == 6.0f && geo.primaryCorners.br == 6.0f);
        CC_CHECK(geo.secondaryCorners.tl == 6.0f && geo.secondaryCorners.bl == 6.0f);
        CC_CHECK(geo.secondaryCorners.tr == 20.0f && geo.secondaryCorners.br == 20.0f);
        CC_CHECK(std::abs((geo.secondaryRect.x - geo.primaryRect.right()) - 3.0f) < 0.01f);

        CC_CHECK(hitTestSplitButton(btn, geo.primaryRect.x + 10.0f, btn.y + 20.0f) == SplitButtonPart::Primary);
        CC_CHECK(hitTestSplitButton(btn, geo.secondaryRect.x + 10.0f, btn.y + 20.0f) == SplitButtonPart::Secondary);
        CC_CHECK(hitTestSplitButton(btn, btn.x - 5.0f, btn.y + 20.0f) == SplitButtonPart::None);
    }

    // 6. Circular Progress Ring geometry (0%, 25%, 75%, 100%)
    {
        const Rect ring{10.0f, 10.0f, 80.0f, 80.0f};
        const auto p0 = computeCircularProgressRingGeometry(ring, 0.0f, 12.0f);
        CC_CHECK(!p0.hasProgressArc);
        CC_CHECK(!p0.isFullCircle);
        CC_CHECK(std::abs(p0.strokeWidth - 12.0f) < 0.001f);

        const auto p25 = computeCircularProgressRingGeometry(ring, 0.25f, 12.0f);
        CC_CHECK(p25.hasProgressArc);
        CC_CHECK(!p25.largeArc);
        CC_CHECK(!p25.isFullCircle);
        CC_CHECK(p25.endX > p25.cx);
        CC_CHECK(std::abs(p25.endY - p25.cy) < 0.01f);

        const auto p75 = computeCircularProgressRingGeometry(ring, 0.75f, 12.0f);
        CC_CHECK(p75.hasProgressArc);
        CC_CHECK(p75.largeArc);
        CC_CHECK(p75.endX < p75.cx);

        const auto p100 = computeCircularProgressRingGeometry(ring, 1.0f, 12.0f);
        CC_CHECK(p100.hasProgressArc);
        CC_CHECK(p100.isFullCircle);
    }

    // 7. Layout automatic SegmentPosition grouping & tabularNumerals tagging
    {
        ControlCenterState st;
        st.activePage = PageId::Island;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 900.0f;
        const auto theme = makeTheme(ThemeMode::Light);
        const auto layout = computeLayout(st, theme);

        bool sawFirst = false;
        bool sawLast = false;
        bool sawTabular = false;
        for (const auto& it : layout.items) {
            if (it.kind == LayoutItemKind::SwitchRow) {
                if (it.segmentPosition == SegmentPosition::First) sawFirst = true;
                if (it.segmentPosition == SegmentPosition::Last) sawLast = true;
            }
            if (it.tabularNumerals) sawTabular = true;
        }
        CC_CHECK(sawFirst);
        CC_CHECK(sawLast);
        CC_CHECK(sawTabular);
    }

    // 8. IconId::ChevronDown validity & UIA tree roles for SplitButton / CircularProgressRing
    {
        const auto& chev = getIcon(IconId::ChevronDown);
        CC_CHECK(!chev.commands.empty());
        CC_CHECK(chev.viewBox == 24.0f);

        ControlCenterState st;
        LayoutTree synthetic;
        synthetic.viewportWidth = 800.0f;
        synthetic.viewportHeight = 600.0f;
        synthetic.contentViewportRect = Rect{0.0f, 0.0f, 800.0f, 600.0f};

        LayoutItem split;
        split.id = "test.split";
        split.splitSecondaryId = "test.split.menu";
        split.kind = LayoutItemKind::SplitButton;
        split.rect = Rect{20.0f, 20.0f, 180.0f, 40.0f};
        split.title = "Export";
        split.icon = IconId::Download;
        split.splitSecondaryIcon = IconId::ChevronDown;
        split.interactive = true;
        synthetic.items.push_back(split);

        LayoutItem ring;
        ring.id = "test.ring";
        ring.kind = LayoutItemKind::CircularProgressRing;
        ring.rect = Rect{220.0f, 20.0f, 80.0f, 80.0f};
        ring.title = "Quota";
        ring.valueText = "72%";
        ring.value = 0.72f;
        ring.tabularNumerals = true;
        synthetic.items.push_back(ring);

        const auto uia = buildUiaTreeSnapshot(synthetic, st);
        const auto* splitNode = findUiaNodeById(uia, "test.split");
        const auto* ringNode = findUiaNodeById(uia, "test.ring");
        CC_CHECK(splitNode != nullptr && splitNode->role == UiaRole::Button);
        CC_CHECK(ringNode != nullptr && ringNode->role == UiaRole::StatusBar);

        // SVG renderer must render SplitButton & CircularProgressRing cleanly with tabular-nums CSS and zero COUI-banned shadows/specular
        const std::string svg = renderControlCenterSvg(st, synthetic, makeTheme(ThemeMode::Light));
        CC_CHECK(svg.find("font-variant-numeric: tabular-nums") != std::string::npos);
        CC_CHECK(svg.find("class=\"tnum\"") != std::string::npos);
        CC_CHECK(svg.find("stroke-linecap=\"round\"") != std::string::npos);
        CC_CHECK(svg.find("Export") != std::string::npos);
        CC_CHECK(svg.find("72%") != std::string::npos);
        CC_CHECK(svg.find("cardShadow") == std::string::npos);
        CC_CHECK(svg.find("accentShadow") == std::string::npos);
        CC_CHECK(svg.find("specularStroke") == std::string::npos);
        CC_CHECK(svg.find("ambientTL") == std::string::npos);

        // 40px full-pill search capsule in layout
        st.activePage = PageId::Island;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 900.0f;
        const auto searchLayout = computeLayout(st, makeTheme(ThemeMode::Light));
        bool foundSearch = false;
        for (const auto& it : searchLayout.items) {
            if (it.id == "input_settings_search") {
                foundSearch = true;
                CC_CHECK(std::abs(it.rect.h - 40.0f) < 0.01f);
                CC_CHECK(it.radius >= 999.0f);
            }
        }
        CC_CHECK(foundSearch);
    }

    std::cout << "m3e_primitives_test PASSED\n";
    return 0;
}
