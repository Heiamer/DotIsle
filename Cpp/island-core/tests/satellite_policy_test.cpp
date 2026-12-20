#include "satellite_policy.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++gFailures;
    }
}

void testIdleFreshInstallNeverShowsSatellite() {
    using namespace island;
    SatelliteEligibilityContext emptyCtx{};
    // Empty or single component
    check(selectSatelliteSecondary({}, L"music", emptyCtx).empty(), "empty components -> no satellite");
    check(selectSatelliteSecondary({L"music"}, L"music", emptyCtx).empty(), "single component -> no satellite");

    // Idle resident + passive clipboard + inactive music must never produce a satellite
    const std::vector<std::wstring> idleComps = {L"music", L"clipboard", L"resident"};
    check(selectSatelliteSecondary(idleComps, L"music", emptyCtx).empty(),
          "idle music + clipboard + resident -> no satellite");
    check(selectSatelliteSecondary(idleComps, L"resident", emptyCtx).empty(),
          "resident selected with idle music + clipboard -> no satellite");
    check(selectSatelliteSecondary({L"clipboard", L"resident"}, L"clipboard", emptyCtx).empty(),
          "clipboard + resident -> no satellite");
}

void testResidentAndClipboardNeverEligibleEvenWithOtherActivities() {
    using namespace island;
    SatelliteEligibilityContext activeMusicCtx{};
    activeMusicCtx.musicActive = true;

    check(!isEligibleSatelliteComponent(L"resident", activeMusicCtx), "resident is never eligible for satellite");
    check(!isEligibleSatelliteComponent(L"clipboard", activeMusicCtx), "clipboard is never eligible for satellite");
    check(selectSatelliteSecondary({L"music", L"resident"}, L"music", activeMusicCtx).empty(),
          "active music + resident must not spawn satellite");
    check(selectSatelliteSecondary({L"music", L"clipboard"}, L"music", activeMusicCtx).empty(),
          "active music + clipboard must not spawn satellite");
}

void testZeroContentActivitiesRejected() {
    using namespace island;
    SatelliteEligibilityContext emptyCtx{};
    check(!isEligibleSatelliteComponent(L"music", emptyCtx), "inactive music rejected");
    check(!isEligibleSatelliteComponent(L"todos", emptyCtx), "empty todos rejected");
    check(!isEligibleSatelliteComponent(L"inbox", emptyCtx), "0-unread inbox rejected");
    check(!isEligibleSatelliteComponent(L"quota", emptyCtx), "unpopulated quota (-1) rejected");
    check(!isEligibleSatelliteComponent(L"aiSession", emptyCtx), "0-active aiSession rejected");
    check(!isEligibleSatelliteComponent(L"im", emptyCtx), "0-unread im rejected");
    check(!isEligibleSatelliteComponent(L"shelf", emptyCtx), "0-item shelf rejected");
    check(!isEligibleSatelliteComponent(L"calendar:reminder", emptyCtx), "inactive calendar rejected");
    check(!isEligibleSatelliteComponent(L"practice:first", emptyCtx), "inactive practice rejected");
}

void testRealSecondaryActivitiesSelected() {
    using namespace island;
    SatelliteEligibilityContext ctx{};
    ctx.musicActive = true;
    ctx.unreadNotifications = 3;
    ctx.quotaPercent = 42;

    // Skips resident & clipboard to pick real active timer
    const std::vector<std::wstring> comps = {L"music", L"resident", L"clipboard", L"timer:focus-1"};
    check(selectSatelliteSecondary(comps, L"music", ctx) == L"timer:focus-1",
          "skips resident/clipboard and picks active timer");

    // Wraps around from timer back to active music
    check(selectSatelliteSecondary(comps, L"timer:focus-1", ctx) == L"music", "wraps around to active music");

    // Unread inbox qualifies when unread > 0
    check(selectSatelliteSecondary({L"music", L"inbox"}, L"music", ctx) == L"inbox", "unread inbox qualifies");

    // Quota with valid reading qualifies
    check(selectSatelliteSecondary({L"music", L"quota"}, L"music", ctx) == L"quota", "populated quota qualifies");
}

void testHasValidSatelliteContentGuard() {
    using namespace island;
    check(!hasValidSatelliteContent(L"", L"1", 50, 50), "empty secondary rejected");
    check(!hasValidSatelliteContent(L"resident", L"CPU", 40, -1), "resident never valid satellite content");
    check(!hasValidSatelliteContent(L"clipboard", L"3", -1, -1), "clipboard never valid satellite content");
    check(!hasValidSatelliteContent(L"inbox", L"", -1, -1), "inbox with empty label and no percent rejected");
    check(hasValidSatelliteContent(L"inbox", L"3", -1, -1), "inbox with unread count label accepted");
    check(!hasValidSatelliteContent(L"quota", L"", -1, -1), "quota with no reading rejected");
    check(hasValidSatelliteContent(L"quota", L"", -1, 65), "quota with residentQuotaPct accepted");
    check(hasValidSatelliteContent(L"music", L"", -1, -1), "music secondary accepted");
    check(hasValidSatelliteContent(L"timer:1", L"", -1, -1), "timer secondary accepted");
    check(!hasValidSatelliteContent(L"aiSession", L"", -1, -1), "aiSession empty shell rejected");
    check(hasValidSatelliteContent(L"aiSession", L"2", -1, -1), "aiSession with count accepted");
}

} // namespace

int main() {
    testIdleFreshInstallNeverShowsSatellite();
    testResidentAndClipboardNeverEligibleEvenWithOtherActivities();
    testZeroContentActivitiesRejected();
    testRealSecondaryActivitiesSelected();
    testHasValidSatelliteContentGuard();

    if (gFailures != 0) {
        std::fprintf(stderr, "satellite_policy_test: %d failure(s)\n", gFailures);
        return 1;
    }
    std::printf("satellite_policy_test: ALL PASSED\n");
    return 0;
}
