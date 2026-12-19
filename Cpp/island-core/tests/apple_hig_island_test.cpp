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
    expect(defaultActivity.radius == 30, "Baseline Activity::radius preserved at 30 for Expanded Music Card");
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
    in.expandedTarget = L"aiSession";
    const auto fpNonMusic = island::persistent::resolveIslandFrameState(1000, in, cfg);
    expect(std::abs(fpNonMusic.targetRadiusDip - 42.f) < 0.01f,
           "Non-music expanded frame state resolves Apple HIG 42px radius");

    in.expandedTarget = L"music";
    const auto fpMusic = island::persistent::resolveIslandFrameState(1000, in, cfg);
    expect(std::abs(fpMusic.targetRadiusDip - 30.f) < 0.01f && std::abs(fpMusic.targetHeightDip - 168.f) < 0.01f,
           "Expanded Music Card preserves baseline 30px radius and 168px height");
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

void testLiveActivitiesKeyLineConcentricAdaptiveAndCap() {
    using namespace island::apple_hig;

    // 1. Key Line: dark-mode activity-keyed outline in [0.22, 0.35] with contrast lift
    const auto klAiAppr = resolveKeyLineStyle(ActivityToneKind::AiApproval, 0u, 1.0f, true);
    expect(klAiAppr.rgb == kSystemOrange, "AI approval Key Line uses #FF9F0A");
    expect(klAiAppr.alpha >= kKeyLineMinAlpha && klAiAppr.alpha <= kKeyLineMaxAlpha,
           "AI approval Key Line alpha in [0.22, 0.35]");
    const auto klAiRun = resolveKeyLineStyle(ActivityToneKind::AiRunning, 0u, 2.0f, true);
    expect(klAiRun.rgb == kSystemBlue && std::abs(klAiRun.strokeWidthDip - 0.5f) < 0.01f,
           "AI running Key Line uses #0A84FF and 0.5px at 2x DPI");
    const auto klCalUrg = resolveKeyLineStyle(ActivityToneKind::CalendarUrgent, 0u, 1.0f, true);
    expect(klCalUrg.rgb == kSystemRed && klCalUrg.alpha >= kKeyLineMinAlpha && klCalUrg.alpha <= kKeyLineMaxAlpha,
           "Urgent calendar Key Line uses #FF453A");
    const auto klImDiscord = resolveKeyLineStyle(ActivityToneKind::ImDiscord, 0u, 1.0f, true);
    expect(klImDiscord.rgb == kImDiscordRgb, "IM Discord Key Line uses brand color #5865F2");
    const auto klMusicDark = resolveKeyLineStyle(ActivityToneKind::Music, 0x050505u, 1.0f, true);
    expect(klMusicDark.rgb != 0x050505u, "Very dark media accent is lifted for Key Line visibility on #000000");
    const auto klNeutral = resolveKeyLineStyle(ActivityToneKind::Neutral, 0u, 1.0f, true);
    expect(klNeutral.rgb == kInnerStrokeRgb && std::abs(klNeutral.alpha - kInnerStrokeAlpha) < 0.001f,
           "Neutral fallback uses subtle white border");

    // 2. Concentric inner radius: max(8, outerRadius - padding)
    expect(std::abs(concentricInnerRadius(42.0f, 18.0f) - 24.0f) < 0.01f, "Concentric inner radius: 42 - 18 = 24");
    expect(std::abs(concentricInnerRadius(20.0f, 18.0f) - 8.0f) < 0.01f, "Concentric inner radius clamps to >= 8");
    expect(std::abs(concentricSubRadius(42.0f, 28.0f, 29.0f) - 14.0f) < 0.01f,
           "Concentric sub-element radius for 29px row is 14px");

    // 3. Compact dual-zone balance & narrow-width graceful degradation
    const auto normalSlots = computeCompactSlots(260.0f, 68.0f, 14.0f);
    expect(normalSlots.showTrailing && !normalSlots.narrowMode, "Normal 260px Compact shows both Leading & Trailing");
    expect(normalSlots.leadingX == 14.0f && normalSlots.leadingX + normalSlots.leadingW < normalSlots.trailingX,
           "Compact Leading and Trailing do not overlap");
    expect(normalSlots.trailingW <= (260.0f - 28.0f) * 0.42f + 0.5f, "Compact Trailing capped <= 42% of inner width");

    const auto narrowSlots = computeCompactSlots(160.0f, 68.0f, 14.0f);
    expect(!narrowSlots.showTrailing && narrowSlots.narrowMode && narrowSlots.trailingW == 0.0f,
           "Narrow < 176px Compact gracefully hides Trailing and preserves Leading");

    // 4. Expanded adaptive dynamic height (no dead blank blocks)
    island::Activity aiEmpty{};
    aiEmpty.card = island::Card::aiSession;
    island::Activity aiOne = aiEmpty;
    island::AiSessionRow r1{};
    r1.id = L"s1";
    aiOne.aiSessionRows.push_back(r1);
    island::Activity aiThree = aiOne;
    island::AiSessionRow r2{};
    r2.id = L"s2";
    island::AiSessionRow r3{};
    r3.id = L"s3";
    aiThree.aiSessionRows.push_back(r2);
    aiThree.aiSessionRows.push_back(r3);
    const float h0 = island::ActivityLayout::expandedHeight(aiEmpty);
    const float h1 = island::ActivityLayout::expandedHeight(aiOne);
    const float h3 = island::ActivityLayout::expandedHeight(aiThree);
    expect(h0 < h1 && h1 < h3 && h3 == 168.0f, "Expanded height dynamically adapts: empty < 1 row < 3 rows (168px)");

    island::Activity musicCard{};
    musicCard.card = island::Card::music;
    expect(island::ActivityLayout::expandedHeight(musicCard) == 168.0f, "Music console retains 168px height");

    // 5. Max 2-second animation cap
    expect(kMaxAnimationDurationSec == 2.0 && clampAnimationDurationMs(5000.0) == 2000.0,
           "Animation duration cap enforced at 2.0s / 2000ms");
    island::IslandMorph cappedMorph{};
    cappedMorph.transition({80., 8., 260., 42.}, 21., 0., 0., 0., island::MorphMode::Card, {0., 8., 404., 168.}, 42.,
                           0.0, true, 5000.0);
    expect(!cappedMorph.tick(2.05), "IslandMorph force-settles by 2.0s cap");

    island::Spring cappedSpring{0.0};
    island::Motion slowMotion{};
    slowMotion.duration = 5000.0;
    slowMotion.curve = std::array<double, 4>{0.2, 0.8, 0.2, 1.0};
    expect(!cappedSpring.step(100.0, 2.05, true, slowMotion) && cappedSpring.position == 100.0,
           "Spring trajectory settles within 2.0s cap");

    // 6. Streamlined 2-button interaction restraint
    const float w = island::ActivityLayout::width;
    const auto coreBtns = island::ActivityLayout::coreTwoButtons(w, h1);
    expect(island::ActivityLayout::hit(island::Card::aiSession, w, h1, coreBtns[0].left + 6.f, coreBtns[0].top + 6.f,
                                       true) == island::Control::primary,
           "AI session primary button hit at adaptive height");
    expect(island::ActivityLayout::hit(island::Card::aiSession, w, h1, coreBtns[1].left + 6.f, coreBtns[1].top + 6.f,
                                       true) == island::Control::auxiliary,
           "AI session auxiliary button hit at adaptive height");
    const auto shelfBtns = island::ActivityLayout::shelfButtons(w, h1);
    expect(shelfBtns.size() == kMaxExpandedCoreButtons, "Shelf expanded bar restrained to 2 core buttons");
}

} // namespace

int main() {
    testAppleHigTokensAndGeometry();
    testElasticSpringAndStateGeometry();
    testPersistentStripZonesPreserved();
    testAiSessionBottomAndRowRouting();
    testImCalendarPluginShelfAndMultiMonitor();
    testLiveActivitiesKeyLineConcentricAdaptiveAndCap();

    if (failures == 0) {
        std::printf("apple_hig_island_test: ALL PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "apple_hig_island_test: %d FAILED\n", failures);
    return 1;
}
