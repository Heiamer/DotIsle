#include "widget_snapshot_diff.h"

#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void expect(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++gFailures;
    }
}

#define EXPECT(expr) expect((expr), #expr, __LINE__)

using namespace island::widget_snapshot;

SnapshotDomainFingerprints makeBaselineSnapshot() {
    SnapshotDomainFingerprints fp{};
    fp.setDomain(0, fnv1a64("{\"cpuPercent\":12,\"memoryPercent\":45}"));
    fp.setDomain(1, fnv1a64("{\"title\":\"Song A\",\"playing\":true}"));
    fp.setDomain(2, fnv1a64("[{\"id\":\"t1\",\"title\":\"Task\"}]"));
    fp.setDomain(3, fnv1a64("{\"temp\":22}|Beijing"));
    fp.setDomain(4, fnv1a64("[{\"name\":\"AirPods\",\"pct\":90}]"));
    fp.setDomain(5, fnv1a64("{\"drankMl\":750}"));
    fp.setDomain(6, fnv1a64("{\"hydration\":{\"dailyGoalMl\":2000}}"));
    fp.setDomain(7, fnv1a64("{\"providers\":[]}"));
    fp.setDomain(8, fnv1a64("{\"todayMs\":1800000}"));
    fp.setDomain(9, fnv1a64("{\"todayMs\":3600000}"));
    fp.setDomain(10, fnv1a64("{\"items\":[]}"));
    fp.setDomain(11, fnv1a64("[{\"id\":\"demo\"}]"));
    fp.setDomain(12, fnv1a64("[{\"id\":\"p1\",\"clock\":\"25:00\"}]"));
    fp.setDomain(13, fnv1a64("clip-seq:1"));
    return fp;
}

void testDomainSubscriptions() {
    // Static / config-only cards subscribe to DomainNone.
    EXPECT(subscribedDomainsForKind(L"note") == DomainNone);
    EXPECT(subscribedDomainsForKind(L"quote") == DomainNone);
    EXPECT(subscribedDomainsForKind(L"photoFrame") == DomainNone);
    EXPECT(subscribedDomainsForKind(L"clock") == DomainNone);
    EXPECT(subscribedDomainsForKind(L"worldClock") == DomainNone);
    EXPECT(subscribedDomainsForKind(L"launcher") == DomainNone);

    // Calendar & miniCalendar subscribe only to DomainTodos (not systemMetrics or media).
    EXPECT(subscribedDomainsForKind(L"calendar") == DomainTodos);
    EXPECT(subscribedDomainsForKind(L"miniCalendar") == DomainTodos);

    // Live domain cards subscribe to their exact domains.
    EXPECT(subscribedDomainsForKind(L"system") == DomainSystemMetrics);
    EXPECT(subscribedDomainsForKind(L"systemPro") == DomainSystemMetrics);
    EXPECT(subscribedDomainsForKind(L"volumeSlider") == DomainSystemMetrics);
    EXPECT(subscribedDomainsForKind(L"battery") == (DomainSystemMetrics | DomainDeviceBatteries));
    EXPECT(subscribedDomainsForKind(L"wireless") == DomainDeviceBatteries);
    EXPECT(subscribedDomainsForKind(L"music") == DomainMedia);
    EXPECT(subscribedDomainsForKind(L"todos") == DomainTodos);
    EXPECT(subscribedDomainsForKind(L"weather") == DomainWeather);
    EXPECT(subscribedDomainsForKind(L"daylight") == DomainWeather);
    EXPECT(subscribedDomainsForKind(L"focus") == DomainTimers);
    EXPECT(subscribedDomainsForKind(L"hydration") == (DomainHydrationToday | DomainReminderPlugins));
    EXPECT(subscribedDomainsForKind(L"waterGoal") == (DomainHydrationToday | DomainReminderPlugins));
    EXPECT(subscribedDomainsForKind(L"aiQuota") == DomainAiQuota);
    EXPECT(subscribedDomainsForKind(L"focusStats") == DomainFocusStats);
    EXPECT(subscribedDomainsForKind(L"screenTime") == DomainScreenTime);
    EXPECT(subscribedDomainsForKind(L"activityRings") ==
           (DomainTodos | DomainFocusStats | DomainHydrationToday | DomainReminderPlugins));
    EXPECT(subscribedDomainsForKind(L"dropzone") == DomainShelf);
    EXPECT(subscribedDomainsForKind(L"plugin") == DomainDesktopPlugins);
    EXPECT(subscribedDomainsForKind(L"clipboard") == DomainClipboard);

    // Unrecognized / future widget kinds default to DomainAll so they never stay stale.
    EXPECT(subscribedDomainsForKind(L"futureExperimentalCard") == DomainAll);
    EXPECT(subscribedDomainsForKind(L"") == DomainAll);
}

void testSingleDomainDiffAndUnknownFallback() {
    auto snap = makeBaselineSnapshot();
    const uint64_t cfg = fnv1a64("{\"title\":\"Card\"}");

    WidgetSnapshotStamp noteStamp{};
    WidgetSnapshotStamp calendarStamp{};
    WidgetSnapshotStamp musicStamp{};
    WidgetSnapshotStamp cpuStamp{};
    WidgetSnapshotStamp waterStamp{};
    WidgetSnapshotStamp unknownStamp{};

    // First snapshot always dirties every widget.
    EXPECT(noteStamp.updateAndShouldDirty(L"note", snap, cfg, 0, 1.0));
    EXPECT(calendarStamp.updateAndShouldDirty(L"calendar", snap, cfg, 0, 1.0));
    EXPECT(musicStamp.updateAndShouldDirty(L"music", snap, cfg, 0, 1.0));
    EXPECT(cpuStamp.updateAndShouldDirty(L"system", snap, cfg, 0, 1.0));
    EXPECT(waterStamp.updateAndShouldDirty(L"hydration", snap, cfg, 0, 1.0));
    EXPECT(unknownStamp.updateAndShouldDirty(L"brandNewWidget", snap, cfg, 0, 1.0));

    // Identical snapshot dirties nothing.
    EXPECT(!noteStamp.updateAndShouldDirty(L"note", snap, cfg, 0, 1.0));
    EXPECT(!calendarStamp.updateAndShouldDirty(L"calendar", snap, cfg, 0, 1.0));
    EXPECT(!musicStamp.updateAndShouldDirty(L"music", snap, cfg, 0, 1.0));
    EXPECT(!cpuStamp.updateAndShouldDirty(L"system", snap, cfg, 0, 1.0));
    EXPECT(!waterStamp.updateAndShouldDirty(L"hydration", snap, cfg, 0, 1.0));
    EXPECT(!unknownStamp.updateAndShouldDirty(L"brandNewWidget", snap, cfg, 0, 1.0));

    // Updating only systemMetrics dirties system and unknown, leaving note/calendar/music/hydration clean.
    snap.setDomain(0, fnv1a64("{\"cpuPercent\":67,\"memoryPercent\":51}"));
    EXPECT(!noteStamp.updateAndShouldDirty(L"note", snap, cfg, 0, 1.0));
    EXPECT(!calendarStamp.updateAndShouldDirty(L"calendar", snap, cfg, 0, 1.0));
    EXPECT(!musicStamp.updateAndShouldDirty(L"music", snap, cfg, 0, 1.0));
    EXPECT(cpuStamp.updateAndShouldDirty(L"system", snap, cfg, 0, 1.0));
    EXPECT(!waterStamp.updateAndShouldDirty(L"hydration", snap, cfg, 0, 1.0));
    EXPECT(unknownStamp.updateAndShouldDirty(L"brandNewWidget", snap, cfg, 0, 1.0));

    // Updating only hydrationToday dirties hydration and unknown.
    snap.setDomain(5, fnv1a64("{\"drankMl\":1000}"));
    EXPECT(!noteStamp.updateAndShouldDirty(L"note", snap, cfg, 0, 1.0));
    EXPECT(!cpuStamp.updateAndShouldDirty(L"system", snap, cfg, 0, 1.0));
    EXPECT(waterStamp.updateAndShouldDirty(L"hydration", snap, cfg, 0, 1.0));
    EXPECT(unknownStamp.updateAndShouldDirty(L"brandNewWidget", snap, cfg, 0, 1.0));

    // Updating per-widget config dirties note even when no snapshot domain changed.
    const uint64_t nextCfg = fnv1a64("{\"title\":\"Updated Note\"}");
    EXPECT(noteStamp.updateAndShouldDirty(L"note", snap, nextCfg, 0, 1.0));
    EXPECT(!noteStamp.updateAndShouldDirty(L"note", snap, nextCfg, 0, 1.0));

    // Updating per-widget widgetData dirties weather without changing global snapshot domains.
    WidgetSnapshotStamp weatherStamp{};
    EXPECT(weatherStamp.updateAndShouldDirty(L"weather", snap, cfg, fnv1a64("{\"temp\":18}"), 1.0));
    EXPECT(!weatherStamp.updateAndShouldDirty(L"weather", snap, cfg, fnv1a64("{\"temp\":18}"), 1.0));
    EXPECT(weatherStamp.updateAndShouldDirty(L"weather", snap, cfg, fnv1a64("{\"temp\":19}"), 1.0));

    // Updating DomainClipboard dirties clipboard and unknown without dirtying unrelated cards.
    WidgetSnapshotStamp clipboardStamp{};
    EXPECT(clipboardStamp.updateAndShouldDirty(L"clipboard", snap, cfg, 0, 1.0));
    EXPECT(!clipboardStamp.updateAndShouldDirty(L"clipboard", snap, cfg, 0, 1.0));
    snap.setDomain(13, fnv1a64("clip-seq:2"));
    EXPECT(clipboardStamp.updateAndShouldDirty(L"clipboard", snap, cfg, 0, 1.0));
    EXPECT(!clipboardStamp.updateAndShouldDirty(L"clipboard", snap, cfg, 0, 1.0));
    EXPECT(!noteStamp.updateAndShouldDirty(L"note", snap, nextCfg, 0, 1.0));
    EXPECT(!cpuStamp.updateAndShouldDirty(L"system", snap, cfg, 0, 1.0));
    EXPECT(!musicStamp.updateAndShouldDirty(L"music", snap, cfg, 0, 1.0));
    EXPECT(unknownStamp.updateAndShouldDirty(L"brandNewWidget", snap, cfg, 0, 1.0));
}

void testTextFormatCacheAndLocaleInvalidation() {
    BoundedTextFormatCache<std::shared_ptr<int>, 4> cache;
    int factoryCalls = 0;

    auto getFmt = [&](float sz, uint16_t w, uint8_t align, bool wrap, bool hero, bool clock, uint64_t gen) {
        const auto key = makeTextFormatCacheKey(sz, w, align, wrap, hero, clock, gen);
        return cache.getOrCreate(key, [&]() {
            ++factoryCalls;
            return std::make_shared<int>(factoryCalls);
        });
    };

    auto f1 = getFmt(13.5f, 600, 0, false, false, false, 1);
    auto f2 = getFmt(13.5f, 600, 0, false, false, false, 1);
    EXPECT(f1 == f2);
    EXPECT(factoryCalls == 1);
    EXPECT(cache.hits() == 1);
    EXPECT(cache.misses() == 1);

    // Clock font and numeric hero use distinct cache keys.
    auto fClock = getFmt(13.5f, 400, 2, false, false, true, 1);
    auto fHero = getFmt(48.0f, 700, 0, false, true, false, 1);
    EXPECT(fClock != f1 && fHero != f1 && fClock != fHero);
    EXPECT(factoryCalls == 3);

    // Locale generation change invalidates cached entries automatically.
    auto f1En = getFmt(13.5f, 600, 0, false, false, false, 2);
    EXPECT(f1En != f1);
    EXPECT(cache.size() == 1);
    EXPECT(factoryCalls == 4);

    // Bounded capacity (MaxEntries = 4) never grows past limit.
    for (int i = 0; i < 8; ++i) {
        (void)getFmt(10.f + static_cast<float>(i), 400, 0, false, false, false, 2);
        EXPECT(cache.size() <= 4);
    }

    // Explicit clear resets cache.
    cache.clear();
    EXPECT(cache.size() == 0);
}

void testSixtySecondBenchmarkHarness() {
    // Simulates 60 consecutive 1 Hz systemMetrics pushes with mixed static and live widgets.
    struct SimWidget {
        std::wstring kind;
        WidgetSnapshotStamp stamp{};
        int repaints = 0;
    };
    std::vector<SimWidget> widgets{
        {L"note"}, {L"quote"}, {L"photoFrame"}, {L"calendar"}, {L"system"}, {L"music"}, {L"hydration"}, {L"systemPro"},
    };
    BoundedTextFormatCache<std::shared_ptr<int>> formatCache;
    int createTextFormatCalls = 0;

    auto paintWidgetFormats = [&](const std::wstring& kind) {
        // Each widget fetches only the 2-3 formats it uses on demand.
        const auto kTitle = makeTextFormatCacheKey(13.5f, 600, 0, false, false, false, 1);
        const auto kHero = makeTextFormatCacheKey(48.0f, 700, 0, false, true, false, 1);
        (void)formatCache.getOrCreate(kTitle, [&]() { return std::make_shared<int>(++createTextFormatCalls); });
        (void)formatCache.getOrCreate(kHero, [&]() { return std::make_shared<int>(++createTextFormatCalls); });
        if (kind == L"note" || kind == L"quote") {
            const auto kBody = makeTextFormatCacheKey(13.5f, 400, 0, true, false, false, 1);
            (void)formatCache.getOrCreate(kBody, [&]() { return std::make_shared<int>(++createTextFormatCalls); });
        }
    };

    auto snap = makeBaselineSnapshot();
    const uint64_t cfg = fnv1a64("{}");

    // Warm-up pass (initial render of all widgets).
    for (auto& w : widgets) {
        if (w.stamp.updateAndShouldDirty(w.kind, snap, cfg, 0, 1.0)) {
            ++w.repaints;
            paintWidgetFormats(w.kind);
        }
    }
    const int warmUpFormats = createTextFormatCalls;
    EXPECT(warmUpFormats == 3);
    for (auto& w : widgets)
        w.repaints = 0;

    // 60 consecutive 1 Hz systemMetrics pushes.
    for (int sec = 1; sec <= 60; ++sec) {
        snap.setDomain(0, fnv1a64("{\"cpuPercent\":" + std::to_string(sec) + "}"));
        for (auto& w : widgets) {
            if (w.stamp.updateAndShouldDirty(w.kind, snap, cfg, 0, 1.0)) {
                ++w.repaints;
                paintWidgetFormats(w.kind);
            }
        }
    }

    // Static cards (note, quote, photoFrame, calendar) and unrelated cards (music, hydration) have ZERO repaints.
    EXPECT(widgets[0].repaints == 0);  // note
    EXPECT(widgets[1].repaints == 0);  // quote
    EXPECT(widgets[2].repaints == 0);  // photoFrame
    EXPECT(widgets[3].repaints == 0);  // calendar
    EXPECT(widgets[4].repaints == 60); // system
    EXPECT(widgets[5].repaints == 0);  // music
    EXPECT(widgets[6].repaints == 0);  // hydration
    EXPECT(widgets[7].repaints == 60); // systemPro

    // Zero steady-state CreateTextFormat allocations after warm-up.
    EXPECT(createTextFormatCalls == warmUpFormats);
}

} // namespace

int main() {
    testDomainSubscriptions();
    testSingleDomainDiffAndUnknownFallback();
    testTextFormatCacheAndLocaleInvalidation();
    testSixtySecondBenchmarkHarness();

    if (gFailures > 0) {
        std::cerr << gFailures << " widget_snapshot_diff_test assertion(s) failed.\n";
        return 1;
    }
    std::cout << "[PASS] widget_snapshot_diff_test\n";
    return 0;
}
