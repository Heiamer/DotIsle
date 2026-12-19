#include "activity.h"
#include "apple_hig.h"
#include "morph.h"
#include "multi_monitor.h"
#include "music.h"
#include "persistent.h"
#include "plugin_cards.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++failures;
    }
}

void testAppleHigTokensAndGeometry() {
    using namespace island::apple_hig;
    expect(kOledSurfaceRgb == 0x000000u, "OLED surface must be pure #000000");
    expect(kOledSurfaceAlpha == 1.0f, "OLED surface must be opaque");
    expect(kInnerStrokeRgb == 0xFFFFFFu, "Inner stroke must be pure white");
    expect(kInnerStrokeAlpha >= 0.10f && kInnerStrokeAlpha <= 0.14f, "Inner stroke opacity in [0.10, 0.14]");
    expect(std::abs(innerStrokeWidthForScale(1.0f) - 1.0f) < 0.01f, "1x DPI inner stroke = 1.0px");
    expect(std::abs(innerStrokeWidthForScale(2.0f) - 0.5f) < 0.01f, "2x DPI inner stroke = 0.5px");
    expect(kExpandedCornerRadiusDip >= 40.f && kExpandedCornerRadiusDip <= 44.f, "Expanded corner radius in [40, 44]");
    expect(expandedRadiusForHeight(168.f) == 42.f, "Expanded 168px card uses 42px squircle radius");
    expect(expandedRadiusForHeight(72.f) == 36.f, "Short card clamps radius to half height");

    expect(kSecondaryCapsuleBg == 0x1C1C1Eu, "Secondary surface #1C1C1E");
    expect(kSecondaryCapsuleHoverBg == 0x2C2C2Eu, "Secondary hover #2C2C2E");
    expect(kSystemBlue == 0x0A84FFu, "Apple semantic blue #0A84FF");
    expect(kSystemGreen == 0x30D158u, "Apple semantic green #30D158");
    expect(kSystemRed == 0xFF453Au, "Apple semantic red #FF453A");

    expect(buttonLabelColor(kSystemBlue) == 0xFFFFFFu, "Primary blue uses white label");
    expect(buttonLabelColor(kSystemRed) == 0xFFFFFFu, "Primary red uses white label");
    expect(buttonLabelColor(kSystemGreen) == 0x000000u, "Primary green uses dark label");
    expect(buttonLabelColor(kSystemOrange) == 0x000000u, "Primary orange uses dark label");
    expect(buttonLabelColor(kSecondaryCapsuleBg) == 0xFFFFFFu, "Secondary button uses white label");

    const auto oled = persistentOledPalette();
    expect(oled.outerBgRgb == 0x000000u, "Persistent strip outer surface must be pure #000000");
    expect(oled.borderRgb == 0xFFFFFFu, "Persistent strip inner border white");
    expect(oled.borderAlpha >= 0.10f && oled.borderAlpha <= 0.14f,
           "Persistent strip inner border opacity in [0.10, 0.14]");
    expect(oled.hoverRgb == 0x2C2C2Eu, "Persistent strip hover surface #2C2C2E");
}

void testElasticSpringAndStateGeometry() {
    expect(std::abs(island::apple_hig::kExpandResponseSec - 0.42) < 1e-6, "Expand response = 0.42s");
    expect(std::abs(island::apple_hig::kExpandDamping - 0.82) < 1e-6, "Expand damping = 0.82");
    expect(std::abs(island::persistent::kSpringMorphExpand.zeta - 0.82) < 1e-6, "Persistent expand spring zeta = 0.82");

    island::Activity defaultActivity{};
    expect(defaultActivity.radius == 42, "Default expanded Activity radius = 42");
    island::Motion defaultMotion{};
    expect(defaultMotion.duration == 480, "Baseline Motion::duration preserved at 480ms");

    island::IslandMorph morph{};
    const island::MorphRect compact{80.f, 8.f, 260.f, 42.f};
    const island::MorphRect expanded{0.f, 8.f, 420.f, 168.f};
    morph.transition(compact, 21.0, 0.0, 0.0, 0.0, island::MorphMode::Card, expanded, 42.0, 0.0, true, 420.0);
    double maxH = 0.0;
    for (int step = 1; step <= 60; ++step) {
        const double sec = step * 0.016;
        const auto pres = morph.presentation(sec, 600.0, 300.0);
        if (pres.rect.h > maxH) maxH = pres.rect.h;
    }
    expect(maxH > expanded.h, "Underdamped 0.82 spring should exhibit subtle elastic overshoot on expand");
    const auto settled = morph.presentation(0.95, 600.0, 300.0);
    expect(std::abs(settled.rect.h - expanded.h) < 0.5, "Morph settles to expanded height");
    expect(std::abs(settled.radius - 42.0) < 0.5, "Morph settles to 42px squircle radius");

    island::persistent::Config cfg{};
    cfg.mode = island::persistent::Mode::AlwaysOn;
    island::persistent::RuntimeInputs in{};
    in.isExpanded = true;
    const auto fp = island::persistent::resolveIslandFrameState(1000, in, cfg);
    expect(std::abs(fp.targetRadiusDip - 42.f) < 0.01f, "Expanded frame state resolves 42px radius");
}

void testPersistentStripZonesPreserved() {
    island::persistent::Config cfg{};
    cfg.mode = island::persistent::Mode::AlwaysOn;
    cfg.stripStyle = island::persistent::StripStyle::PillGrouped;
    island::persistent::PillBarMetrics metrics{};
    metrics.hasMediaTitle = true;
    metrics.mediaText = L"Now Playing";
    metrics.hasWeather = true;
    const auto layout = island::persistent::buildPillBarLayout(cfg, metrics, 1920.f, 1.0f);
    expect(layout.totalHeightDip == 42.f, "Persistent pill strip height remains 42px");
    expect(layout.outerRadiusDip == 21.f, "Persistent pill strip outer radius remains 21px");
    expect(layout.groups.size() == 3, "Persistent strip retains Media / Telemetry / Environment groups");
    expect(layout.hitZones.size() >= 5, "Persistent strip retains all interactive hit zones");
    for (const auto& hz : layout.hitZones) {
        const float cx = (hz.rect.left + hz.rect.right) * 0.5f;
        const float cy = (hz.rect.top + hz.rect.bottom) * 0.5f;
        const auto hit = island::persistent::hitTestPillBar(layout, cx, cy);
        expect(hit.zoneIndex >= 0 && hit.zoneId == hz.id, "Persistent hit zone round-trips via hitTestPillBar");
    }
}

void testAiSessionBottomAndRowRouting() {
    island::Activity card{};
    card.card = island::Card::aiSession;
    card.id = L"aiSession";

    island::AiSessionRow running{};
    running.id = L"sess-run-1";
    running.status = L"running";
    running.canFocus = true;

    island::AiSessionRow awaiting{};
    awaiting.id = L"sess-appr-2";
    awaiting.status = L"awaiting_approval";
    awaiting.awaitingApproval = true;
    awaiting.canFocus = true;

    card.aiSessionRows = {running, awaiting};
    const auto apprTarget = island::resolveAiSessionBottomTarget(card);
    expect(apprTarget.mode == island::AiSessionBottomMode::approval,
           "Pending approval switches AI bottom bar to approval mode");
    expect(apprTarget.approvalSessionId == L"sess-appr-2", "Approval target selects pending approval session");
    expect(apprTarget.focusSessionId == L"sess-appr-2", "Focus target prefers pending approval session");

    card.aiSessionRows = {running};
    const auto focusTarget = island::resolveAiSessionBottomTarget(card);
    expect(focusTarget.mode == island::AiSessionBottomMode::focus, "No approval switches AI bottom bar to focus mode");
    expect(focusTarget.focusSessionId == L"sess-run-1", "Focus target selects active focusable session");

    const float w = island::ActivityLayout::width;
    const auto gAppr = island::ActivityLayout::aiSessionRowGeometry(w, 0, true, true);
    expect(gAppr.hitTest(gAppr.approveBox.left + 4.f, gAppr.approveBox.top + 4.f) ==
               island::ActivityLayout::AiSessionRowAction::approve,
           "AI row approve pill hit");
    expect(gAppr.hitTest(gAppr.rejectBox.left + 4.f, gAppr.rejectBox.top + 4.f) ==
               island::ActivityLayout::AiSessionRowAction::reject,
           "AI row reject pill hit");
    expect(gAppr.hitTest(gAppr.focusBox.left + 4.f, gAppr.focusBox.top + 4.f) ==
               island::ActivityLayout::AiSessionRowAction::focus,
           "AI row focus pill hit");

    const auto gNorm = island::ActivityLayout::aiSessionRowGeometry(w, 0, false, true);
    expect(gNorm.hitTest(gNorm.dismissBox.left + 4.f, gNorm.dismissBox.top + 4.f) ==
               island::ActivityLayout::AiSessionRowAction::dismiss,
           "AI row dismiss pill hit");
}

void testImCalendarPluginShelfAndMultiMonitor() {
    const float w = island::ActivityLayout::width;
    const float h = island::ActivityLayout::height;

    // IM 6-source row hit-testing
    const auto imG = island::ActivityLayout::imRowGeometry(w, 0, true);
    expect(imG.hitTest(imG.focusBox.left + 4.f, imG.focusBox.top + 4.f) == island::ActivityLayout::ImRowAction::focus,
           "IM focus button hit");
    expect(imG.hitTest(imG.readBox.left + 4.f, imG.readBox.top + 4.f) == island::ActivityLayout::ImRowAction::markRead,
           "IM markRead button hit");

    // Calendar reminder pluginActionKey routing
    island::Activity cal{};
    cal.card = island::Card::extension;
    cal.id = L"calendar:reminder";
    cal.buttons = {
        {L"calendar/join", L"立即入会", true},
        {L"calendar/snooze", L"推迟 5 分钟", true},
        {L"calendar/dismiss", L"忽略", true},
    };
    expect(island::pluginActionKey(cal, island::Control::extensionFirst) == L"calendar/join",
           "Calendar reminder join button routes via pluginActionKey");
    expect(island::pluginActionKey(cal, island::Control::extensionSecond) == L"calendar/snooze",
           "Calendar reminder snooze button routes via pluginActionKey");
    expect(island::pluginActionKey(cal, island::Control::extensionThird) == L"calendar/dismiss",
           "Calendar reminder dismiss button routes via pluginActionKey");

    // Lightweight plugin card (pcard:) routing
    island::Activity pcard{};
    pcard.card = island::Card::extension;
    pcard.id = L"pcard:pomodoro_ext";
    pcard.buttons = {{L"toggle", L"切换", true}};
    expect(island::pluginActionKey(pcard, island::Control::extensionFirst) == L"pomodoro_ext/toggle",
           "Lightweight pcard: routes action key as <cardId>/<buttonId>");

    // Shelf chip hit-testing
    const auto chip0 = island::ActivityLayout::shelfChipBox(w, h, 0, 2);
    expect(chip0.width > 40.f && chip0.height > 20.f, "Shelf chip 0 geometry valid");
    const auto rm0 = island::ActivityLayout::shelfChipRemoveBox(chip0);
    expect(rm0.contains(rm0.left + 4.f, rm0.top + 4.f), "Shelf chip remove button hit-test");

    // Multi-monitor IndependentPerMonitor plan
    island::multi_monitor::MultiMonitorCoordinator mm{};
    island::multi_monitor::MultiMonitorConfig mmCfg{};
    mmCfg.mode = island::multi_monitor::MultiMonitorMode::IndependentPerMonitor;
    island::multi_monitor::MonitorIslandPolicy p2{};
    p2.monitorId = "DISPLAY2";
    p2.enabled = true;
    p2.anchor = island::multi_monitor::IslandAnchor::TopRight;
    p2.offsetX = 12;
    p2.offsetY = 4;
    mmCfg.monitors.push_back(p2);
    mm.setConfig(mmCfg);

    island::multi_monitor::MonitorDescriptor m1{};
    m1.monitorId = "DISPLAY1";
    m1.deviceName = "\\\\.\\DISPLAY1";
    m1.friendlyName = "Primary";
    m1.primary = true;
    m1.bounds = {0, 0, 2560, 1440};
    m1.workArea = {0, 0, 2560, 1400};
    m1.dpi = 144;

    island::multi_monitor::MonitorDescriptor m2{};
    m2.monitorId = "DISPLAY2";
    m2.deviceName = "\\\\.\\DISPLAY2";
    m2.friendlyName = "Secondary";
    m2.primary = false;
    m2.bounds = {2560, 0, 4480, 1080};
    m2.workArea = {2560, 0, 4480, 1040};
    m2.dpi = 96;

    const auto plan = mm.updateTopology({m1, m2});
    expect(plan.mode == island::multi_monitor::MultiMonitorMode::IndependentPerMonitor,
           "Multi-monitor mode IndependentPerMonitor");
    expect(plan.instances.size() == 2, "Both monitors receive independent island instances");
    const auto* inst2 = plan.findInstance("DISPLAY2");
    expect(inst2 != nullptr && inst2->visible && inst2->anchor == island::multi_monitor::IslandAnchor::TopRight &&
               inst2->offsetX == 12 && inst2->offsetY == 4,
           "Secondary monitor instance preserves anchor and offsets");
}

} // namespace

int main() {
    testAppleHigTokensAndGeometry();
    testElasticSpringAndStateGeometry();
    testPersistentStripZonesPreserved();
    testAiSessionBottomAndRowRouting();
    testImCalendarPluginShelfAndMultiMonitor();

    if (failures == 0) {
        std::printf("apple_hig_island_test: ALL PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "apple_hig_island_test: %d FAILED\n", failures);
    return 1;
}
