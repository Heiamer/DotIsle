#include "widget_render_cache.h"

#include <cstdlib>
#include <iostream>

namespace {

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        std::exit(1);
    }
}

struct FakeCounters {
    int liveBitmaps = 0;
    int liveTargets = 0;
    int liveBrushes = 0;
    int liveShells = 0;
    int liveLayers = 0;
    int liveScalers = 0;
    int totalAllocs = 0;
    int totalReleases = 0;

    bool allReleased() const noexcept {
        return liveBitmaps == 0 && liveTargets == 0 && liveBrushes == 0 && liveShells == 0 && liveLayers == 0 &&
               liveScalers == 0;
    }
};

struct FakeWidgetResources {
    FakeCounters* counters = nullptr;
    bool hasBmp = false;
    bool hasRt = false;
    bool hasBrush = false;
    bool hasShell = false;
    bool hasLayer = false;
    bool hasScaler = false;
    uint32_t builtFactor = 0;

    bool ready(const island::WidgetRenderCacheKey& key) const noexcept {
        if (!hasBmp || !hasRt || !hasBrush || !hasShell || !hasLayer) return false;
        if (key.factor > 1 && !hasScaler) return false;
        return builtFactor == key.factor;
    }

    void reset() noexcept {
        if (counters) {
            if (hasScaler) {
                --counters->liveScalers;
                ++counters->totalReleases;
            }
            if (hasLayer) {
                --counters->liveLayers;
                ++counters->totalReleases;
            }
            if (hasShell) {
                --counters->liveShells;
                ++counters->totalReleases;
            }
            if (hasBrush) {
                --counters->liveBrushes;
                ++counters->totalReleases;
            }
            if (hasRt) {
                --counters->liveTargets;
                ++counters->totalReleases;
            }
            if (hasBmp) {
                --counters->liveBitmaps;
                ++counters->totalReleases;
            }
        }
        hasBmp = false;
        hasRt = false;
        hasBrush = false;
        hasShell = false;
        hasLayer = false;
        hasScaler = false;
        builtFactor = 0;
    }
};

bool buildFakeResources(FakeCounters& counters, FakeWidgetResources& res, const island::WidgetRenderCacheKey& key,
                        int failAtStep = 0) {
    res.counters = &counters;
    res.builtFactor = key.factor;

    res.hasBmp = true;
    ++counters.liveBitmaps;
    ++counters.totalAllocs;
    if (failAtStep == 1) return false;

    res.hasRt = true;
    ++counters.liveTargets;
    ++counters.totalAllocs;
    if (failAtStep == 2) return false;

    res.hasBrush = true;
    ++counters.liveBrushes;
    ++counters.totalAllocs;
    if (failAtStep == 3) return false;

    res.hasShell = true;
    ++counters.liveShells;
    ++counters.totalAllocs;
    if (failAtStep == 4) return false;

    res.hasLayer = true;
    ++counters.liveLayers;
    ++counters.totalAllocs;
    if (failAtStep == 5) return false;

    if (key.factor > 1) {
        res.hasScaler = true;
        ++counters.liveScalers;
        ++counters.totalAllocs;
        if (failAtStep == 6) return false;
    }
    return true;
}

void testSixtyHzReuseAndDimensionOrDpiRebuild() {
    FakeCounters counters;
    int fakeWicA = 1;
    int fakeD2dA = 2;
    int fakeD2dB = 3;

    {
        island::WidgetRenderCacheState<FakeWidgetResources> cache;
        const auto key = island::makeWidgetRenderCacheKey(164, 164, 1.25f, 2, &fakeWicA, &fakeD2dA);
        expect(key.valid(), "key should be valid");
        expect(key.pxW == 205 && key.pxH == 205, "pxW/pxH should round dip * scale");

        // 60 frames at identical (w, h, scale) must allocate only once.
        for (int frame = 0; frame < 60; ++frame) {
            const bool ok = cache.ensure(key, [&](FakeWidgetResources& res, const island::WidgetRenderCacheKey& k) {
                return buildFakeResources(counters, res, k);
            });
            expect(ok, "60Hz frame ensure should succeed");
        }
        expect(cache.rebuilds() == 1, "60Hz animation should build resources exactly once");
        expect(cache.hits() == 59, "remaining 59 frames should hit cache");
        expect(counters.liveBitmaps == 1 && counters.liveTargets == 1 && counters.liveBrushes == 1 &&
                   counters.liveShells == 1 && counters.liveLayers == 1 && counters.liveScalers == 1,
               "exactly one set of WIC/D2D resources should be live");

        // Resize triggers rebuild and releases prior resources.
        const auto mediumKey = island::makeWidgetRenderCacheKey(340, 164, 1.25f, 2, &fakeWicA, &fakeD2dA);
        expect(cache.ensure(mediumKey,
                            [&](FakeWidgetResources& res, const island::WidgetRenderCacheKey& k) {
                                return buildFakeResources(counters, res, k);
                            }),
               "resize rebuild should succeed");
        expect(cache.rebuilds() == 2, "resize should trigger rebuild");
        expect(counters.liveBitmaps == 1 && counters.liveScalers == 1, "prior resources must be released on resize");

        // DPI/scale change triggers rebuild.
        const auto hidpiKey = island::makeWidgetRenderCacheKey(340, 164, 1.50f, 2, &fakeWicA, &fakeD2dA);
        expect(cache.ensure(hidpiKey,
                            [&](FakeWidgetResources& res, const island::WidgetRenderCacheKey& k) {
                                return buildFakeResources(counters, res, k);
                            }),
               "scale change rebuild should succeed");
        expect(cache.rebuilds() == 3, "scale change should trigger rebuild");

        // Factory replacement invalidates stale target/geometry.
        const auto newFactoryKey = island::makeWidgetRenderCacheKey(340, 164, 1.50f, 2, &fakeWicA, &fakeD2dB);
        expect(cache.ensure(newFactoryKey,
                            [&](FakeWidgetResources& res, const island::WidgetRenderCacheKey& k) {
                                return buildFakeResources(counters, res, k);
                            }),
               "factory change rebuild should succeed");
        expect(cache.rebuilds() == 4, "factory change should trigger rebuild");

        // Preview mode (factor == 1) does not allocate a Fant scaler.
        const auto previewKey = island::makeWidgetRenderCacheKey(340, 164, 2.0f, 1, &fakeWicA, &fakeD2dB);
        expect(cache.ensure(previewKey,
                            [&](FakeWidgetResources& res, const island::WidgetRenderCacheKey& k) {
                                return buildFakeResources(counters, res, k);
                            }),
               "preview factor=1 rebuild should succeed");
        expect(counters.liveScalers == 0 && counters.liveBitmaps == 1, "factor=1 should not allocate scaler");
    }

    // Window destruction releases all cached resources without leaks.
    expect(counters.allReleased(), "destructor must release all cached resources");
    expect(counters.totalAllocs == counters.totalReleases, "allocations and releases must balance");
}

void testDeviceLossRecoveryAndPartialFailureCleanup() {
    FakeCounters counters;
    int fakeWic = 1;
    int fakeD2d = 2;

    island::WidgetRenderCacheState<FakeWidgetResources> cache;
    const auto key = island::makeWidgetRenderCacheKey(164, 164, 1.0f, 2, &fakeWic, &fakeD2d);

    // Partial creation failure mid-build must roll back all allocated objects.
    const bool partialOk = cache.ensure(key, [&](FakeWidgetResources& res, const island::WidgetRenderCacheKey& k) {
        return buildFakeResources(counters, res, k, 4);
    });
    expect(!partialOk, "partial failure must return false");
    expect(counters.allReleased(), "partial failure must not leak allocated resources");
    expect(!cache.key().valid(), "partial failure must leave cache key invalid");

    // Simulate D2DERR_RECREATE_TARGET: build succeeds, EndDraw fails on attempt 0 -> invalidate -> retry succeeds.
    int drawAttempts = 0;
    bool recovered = false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!cache.ensure(key, [&](FakeWidgetResources& res, const island::WidgetRenderCacheKey& k) {
                return buildFakeResources(counters, res, k);
            })) {
            break;
        }
        ++drawAttempts;
        const bool deviceLost = (attempt == 0);
        if (deviceLost) {
            cache.invalidate();
            continue;
        }
        recovered = true;
        break;
    }
    expect(recovered && drawAttempts == 2, "device loss must invalidate cache and recover on retry");
    expect(counters.liveBitmaps == 1 && counters.liveTargets == 1 && counters.liveScalers == 1,
           "recovered cache should hold one valid resource set");

    cache.invalidate();
    expect(counters.allReleased(), "explicit invalidate must release all resources");
    expect(counters.totalAllocs == counters.totalReleases, "allocations and releases must balance after recovery");
}

void testInvalidKeysRejected() {
    int fakeWic = 1;
    int fakeD2d = 2;
    expect(!island::makeWidgetRenderCacheKey(0, 164, 1.0f, 2, &fakeWic, &fakeD2d).valid(), "zero width invalid");
    expect(!island::makeWidgetRenderCacheKey(164, 0, 1.0f, 2, &fakeWic, &fakeD2d).valid(), "zero height invalid");
    expect(!island::makeWidgetRenderCacheKey(164, 164, 0.0f, 2, &fakeWic, &fakeD2d).valid(), "zero scale invalid");
    expect(!island::makeWidgetRenderCacheKey(164, 164, 1.0f, 0, &fakeWic, &fakeD2d).valid(), "zero factor invalid");
    expect(!island::makeWidgetRenderCacheKey(164, 164, 1.0f, 2, nullptr, &fakeD2d).valid(), "null wic invalid");
    expect(!island::makeWidgetRenderCacheKey(164, 164, 1.0f, 2, &fakeWic, nullptr).valid(), "null d2d invalid");
}

} // namespace

int main() {
    testSixtyHzReuseAndDimensionOrDpiRebuild();
    testDeviceLossRecoveryAndPartialFailureCleanup();
    testInvalidKeysRejected();
    std::cout << "[PASS] widget_render_cache_test\n";
    return 0;
}
