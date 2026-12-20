#include "cc/render_cache.h"

#include "test_check.h"
#include <iostream>
#include <optional>
#include <string>

int main() {
    using namespace dotisle::cc;

    // 1. BoundedLruCache: hit, miss, overwrite, LRU eviction order, and clear() invalidation.
    {
        BoundedLruCache<std::string, int> cache(3);
        CC_CHECK(cache.empty());
        CC_CHECK(cache.size() == 0);
        CC_CHECK(cache.capacity() == 3);
        CC_CHECK(cache.find("a") == nullptr);
        CC_CHECK(cache.misses() == 1);
        CC_CHECK(cache.hits() == 0);

        CC_CHECK(cache.put("a", 1) != nullptr);
        CC_CHECK(cache.put("b", 2) != nullptr);
        CC_CHECK(cache.put("c", 3) != nullptr);
        CC_CHECK(cache.size() == 3);
        CC_CHECK(cache.evictions() == 0);

        // Touch "a" so "b" becomes least-recently-used.
        int* aVal = cache.find("a");
        CC_CHECK(aVal != nullptr && *aVal == 1);
        CC_CHECK(cache.hits() == 1);

        // Overwriting existing key "c" must update value in-place without eviction.
        int* cVal = cache.put("c", 30);
        CC_CHECK(cVal != nullptr && *cVal == 30);
        CC_CHECK(cache.size() == 3);
        CC_CHECK(cache.evictions() == 0);

        // Inserting "d" must evict "b" (the true LRU entry), keeping "a", "c", "d".
        CC_CHECK(cache.put("d", 4) != nullptr);
        CC_CHECK(cache.size() == 3);
        CC_CHECK(cache.evictions() == 1);
        CC_CHECK(cache.find("b") == nullptr);
        CC_CHECK(cache.find("a") != nullptr && *cache.find("a") == 1);
        CC_CHECK(cache.find("c") != nullptr && *cache.find("c") == 30);
        CC_CHECK(cache.find("d") != nullptr && *cache.find("d") == 4);

        // Simulate device loss / reset via clear(): all entries must be invalidated.
        cache.clear();
        CC_CHECK(cache.empty());
        CC_CHECK(cache.size() == 0);
        CC_CHECK(cache.find("a") == nullptr);
        CC_CHECK(cache.find("c") == nullptr);
        CC_CHECK(cache.find("d") == nullptr);
    }

    // 2. getOrCreate(): factory invoked only on miss; std::nullopt is not cached.
    {
        BoundedLruCache<int, std::string> cache(4);
        int factoryCalls = 0;

        auto* failed = cache.getOrCreate(99, [&]() -> std::optional<std::string> {
            ++factoryCalls;
            return std::nullopt;
        });
        CC_CHECK(failed == nullptr);
        CC_CHECK(factoryCalls == 1);
        CC_CHECK(cache.empty());

        auto* first = cache.getOrCreate(1, [&]() -> std::optional<std::string> {
            ++factoryCalls;
            return std::string("fmt-1");
        });
        CC_CHECK(first != nullptr && *first == "fmt-1");
        CC_CHECK(factoryCalls == 2);
        CC_CHECK(cache.size() == 1);

        auto* second = cache.getOrCreate(1, [&]() -> std::optional<std::string> {
            ++factoryCalls;
            return std::string("should-not-run");
        });
        CC_CHECK(second != nullptr && *second == "fmt-1");
        CC_CHECK(factoryCalls == 2);
        CC_CHECK(cache.hits() == 1);
    }

    // 3. Zero-capacity cache safely disables retention.
    {
        BoundedLruCache<int, int> disabled(0);
        CC_CHECK(disabled.put(1, 100) == nullptr);
        CC_CHECK(disabled.find(1) == nullptr);
        CC_CHECK(disabled.empty());
    }

    // 4. TextFormatKey uniqueness, quantization, and hashing.
    {
        const TextFormatKey kBase = makeTextFormatKey(13.5f, 600, 0, 1, 2, "Segoe UI Variable", "zh-CN");
        const TextFormatKey kSame = makeTextFormatKey(13.52f, 600, 0, 1, 2, "Segoe UI Variable", "zh-CN");
        const TextFormatKey kDiffSize = makeTextFormatKey(14.0f, 600, 0, 1, 2, "Segoe UI Variable", "zh-CN");
        const TextFormatKey kDiffWeight = makeTextFormatKey(13.5f, 700, 0, 1, 2, "Segoe UI Variable", "zh-CN");
        const TextFormatKey kDiffAlign = makeTextFormatKey(13.5f, 600, 2, 1, 2, "Segoe UI Variable", "zh-CN");
        const TextFormatKey kDiffWrap = makeTextFormatKey(13.5f, 600, 0, 0, 2, "Segoe UI Variable", "zh-CN");
        const TextFormatKey kDiffFont = makeTextFormatKey(13.5f, 600, 0, 1, 2, "Microsoft YaHei UI", "zh-CN");
        const TextFormatKey kDiffLocale = makeTextFormatKey(13.5f, 600, 0, 1, 2, "Segoe UI Variable", "en-US");

        TextFormatKeyHash hasher{};
        CC_CHECK(kBase == kSame);
        CC_CHECK(hasher(kBase) == hasher(kSame));
        CC_CHECK(!(kBase == kDiffSize));
        CC_CHECK(!(kBase == kDiffWeight));
        CC_CHECK(!(kBase == kDiffAlign));
        CC_CHECK(!(kBase == kDiffWrap));
        CC_CHECK(!(kBase == kDiffFont));
        CC_CHECK(!(kBase == kDiffLocale));

        BoundedLruCache<TextFormatKey, int, TextFormatKeyHash> fmtCache(8);
        fmtCache.put(kBase, 1);
        fmtCache.put(kDiffWeight, 2);
        fmtCache.put(kDiffFont, 3);
        CC_CHECK(fmtCache.find(kSame) != nullptr && *fmtCache.find(kSame) == 1);
        CC_CHECK(fmtCache.find(kDiffWeight) != nullptr && *fmtCache.find(kDiffWeight) == 2);
        CC_CHECK(fmtCache.find(kDiffFont) != nullptr && *fmtCache.find(kDiffFont) == 3);
    }

    // 5. SquircleKey uniqueness & quarter-pixel quantization.
    {
        const SquircleKey s1 = makeSquircleKey(320.0f, 120.0f, 22.0f);
        const SquircleKey s1Near = makeSquircleKey(320.05f, 119.96f, 22.02f);
        const SquircleKey sDiffW = makeSquircleKey(321.0f, 120.0f, 22.0f);
        const SquircleKey sDiffH = makeSquircleKey(320.0f, 121.0f, 22.0f);
        const SquircleKey sDiffR = makeSquircleKey(320.0f, 120.0f, 16.0f);
        const SquircleKey sClamped = makeSquircleKey(-5.0f, 0.0f, -3.0f);

        SquircleKeyHash hasher{};
        CC_CHECK(s1 == s1Near);
        CC_CHECK(hasher(s1) == hasher(s1Near));
        CC_CHECK(!(s1 == sDiffW));
        CC_CHECK(!(s1 == sDiffH));
        CC_CHECK(!(s1 == sDiffR));
        CC_CHECK(sClamped.widthQuarterPx == 1);
        CC_CHECK(sClamped.heightQuarterPx == 1);
        CC_CHECK(sClamped.radiusQuarterPx == 0);
    }

    // 6. IconGeometryKey & GradientBrushKey uniqueness.
    {
        const IconGeometryKey i1 = makeIconGeometryKey(IconId::Overview);
        const IconGeometryKey i2 = makeIconGeometryKey(IconId::Palette);
        CC_CHECK(!(i1 == i2));

        BoundedLruCache<IconGeometryKey, int, IconGeometryKeyHash> iconCache(2);
        iconCache.put(i1, 10);
        iconCache.put(i2, 20);
        CC_CHECK(iconCache.find(i1) != nullptr && *iconCache.find(i1) == 10);
        iconCache.put(makeIconGeometryKey(IconId::System), 30);
        CC_CHECK(iconCache.size() == 2);
        CC_CHECK(iconCache.find(i2) == nullptr);
        CC_CHECK(iconCache.find(i1) != nullptr);

        const Gradient g1{Color::fromHex(0x2563EB, 1.0f), Color::fromHex(0x6EA8FF, 1.0f)};
        const Gradient g2{Color::fromHex(0x2563EB, 0.5f), Color::fromHex(0x6EA8FF, 1.0f)};
        const GradientBrushKey gk1 = makeGradientBrushKey(g1, 200.0f, 44.0f);
        const GradientBrushKey gk2 = makeGradientBrushKey(g2, 200.0f, 44.0f);
        const GradientBrushKey gk3 = makeGradientBrushKey(g1, 240.0f, 44.0f);
        CC_CHECK(!(gk1 == gk2));
        CC_CHECK(!(gk1 == gk3));
    }

    // 7. AsymmetricRectKey quantization, clamping, cache hit, eviction, and clear().
    {
        const AsymmetricRectKey a1 = makeAsymmetricRectKey(220.0f, 44.0f, 22.0f, 6.0f, 6.0f, 22.0f);
        const AsymmetricRectKey a1Near = makeAsymmetricRectKey(220.04f, 43.97f, 22.02f, 6.01f, 5.99f, 21.98f);
        const AsymmetricRectKey a1PillClamped = makeAsymmetricRectKey(220.0f, 44.0f, 9999.0f, 6.0f, 6.0f, 9999.0f);
        const AsymmetricRectKey aDiffCorner = makeAsymmetricRectKey(220.0f, 44.0f, 6.0f, 22.0f, 22.0f, 6.0f);
        const AsymmetricRectKey aDiffSize = makeAsymmetricRectKey(240.0f, 44.0f, 22.0f, 6.0f, 6.0f, 22.0f);
        const AsymmetricRectKey aClampedNeg = makeAsymmetricRectKey(-4.0f, 0.0f, -2.0f, 10.0f, 5.0f, -1.0f);

        AsymmetricRectKeyHash hasher{};
        CC_CHECK(a1 == a1Near);
        CC_CHECK(a1 == a1PillClamped);
        CC_CHECK(hasher(a1) == hasher(a1Near));
        CC_CHECK(hasher(a1) == hasher(a1PillClamped));
        CC_CHECK(!(a1 == aDiffCorner));
        CC_CHECK(!(a1 == aDiffSize));
        CC_CHECK(aClampedNeg.widthQuarterPx == 1);
        CC_CHECK(aClampedNeg.heightQuarterPx == 1);
        CC_CHECK(aClampedNeg.tlQuarterPx == 0);
        CC_CHECK(aClampedNeg.trQuarterPx == 0);

        BoundedLruCache<AsymmetricRectKey, int, AsymmetricRectKeyHash> asymCache(2);
        asymCache.put(a1, 101);
        asymCache.put(aDiffCorner, 102);
        CC_CHECK(asymCache.find(a1Near) != nullptr && *asymCache.find(a1Near) == 101);
        CC_CHECK(asymCache.hits() == 2);

        // Inserting a third key must evict aDiffCorner (LRU) while keeping a1 and aDiffSize.
        asymCache.put(aDiffSize, 103);
        CC_CHECK(asymCache.size() == 2);
        CC_CHECK(asymCache.evictions() == 1);
        CC_CHECK(asymCache.find(aDiffCorner) == nullptr);
        CC_CHECK(asymCache.find(a1) != nullptr && *asymCache.find(a1) == 101);
        CC_CHECK(asymCache.find(aDiffSize) != nullptr && *asymCache.find(aDiffSize) == 103);

        asymCache.clear();
        CC_CHECK(asymCache.empty());
        CC_CHECK(asymCache.find(a1) == nullptr);
    }

    // 8. ArcGaugeKey quantization, clamping, cache hit, eviction, and clear().
    {
        const ArcGaugeKey g1 = makeArcGaugeKey(48.0f, 135.0f);
        const ArcGaugeKey g1Near = makeArcGaugeKey(48.04f, 135.02f);
        const ArcGaugeKey gDiffRadius = makeArcGaugeKey(52.0f, 135.0f);
        const ArcGaugeKey gDiffSweep = makeArcGaugeKey(48.0f, 270.0f);
        const ArcGaugeKey gClampedLow = makeArcGaugeKey(-3.0f, -20.0f);
        const ArcGaugeKey gClampedHigh = makeArcGaugeKey(48.0f, 420.0f);

        ArcGaugeKeyHash hasher{};
        CC_CHECK(g1 == g1Near);
        CC_CHECK(hasher(g1) == hasher(g1Near));
        CC_CHECK(!(g1 == gDiffRadius));
        CC_CHECK(!(g1 == gDiffSweep));
        CC_CHECK(gClampedLow.radiusQuarterPx == 1);
        CC_CHECK(gClampedLow.sweepTenthsDeg == 0);
        CC_CHECK(gClampedHigh.sweepTenthsDeg == 3600);

        BoundedLruCache<ArcGaugeKey, int, ArcGaugeKeyHash> arcCache(2);
        arcCache.put(g1, 201);
        arcCache.put(gDiffRadius, 202);
        CC_CHECK(arcCache.find(g1Near) != nullptr && *arcCache.find(g1Near) == 201);
        CC_CHECK(arcCache.hits() == 2);

        // Inserting a third key must evict gDiffRadius (LRU) while keeping g1 and gDiffSweep.
        arcCache.put(gDiffSweep, 203);
        CC_CHECK(arcCache.size() == 2);
        CC_CHECK(arcCache.evictions() == 1);
        CC_CHECK(arcCache.find(gDiffRadius) == nullptr);
        CC_CHECK(arcCache.find(g1) != nullptr && *arcCache.find(g1) == 201);
        CC_CHECK(arcCache.find(gDiffSweep) != nullptr && *arcCache.find(gDiffSweep) == 203);

        arcCache.clear();
        CC_CHECK(arcCache.empty());
        CC_CHECK(arcCache.find(g1) == nullptr);
    }

    // 9. isItemVisibleInViewport: visible, offscreen, margin overlap, overscroll/parallax, degenerate viewport.
    {
        const Rect vp{224.0f, 0.0f, 976.0f, 760.0f};
        CC_CHECK(isItemVisibleInViewport(Rect{252.0f, 100.0f, 920.0f, 120.0f}, vp));
        CC_CHECK(!isItemVisibleInViewport(Rect{252.0f, -200.0f, 920.0f, 120.0f}, vp));
        CC_CHECK(!isItemVisibleInViewport(Rect{252.0f, 800.0f, 920.0f, 120.0f}, vp));
        CC_CHECK(!isItemVisibleInViewport(Rect{1300.0f, 100.0f, 200.0f, 120.0f}, vp));

        // Within conservative 12px margin above/below viewport must remain visible (focus ring / scale safety).
        CC_CHECK(isItemVisibleInViewport(Rect{252.0f, -60.0f, 920.0f, 52.0f}, vp, 0.0f, 0.0f, 12.0f));
        CC_CHECK(isItemVisibleInViewport(Rect{252.0f, 770.0f, 920.0f, 40.0f}, vp, 0.0f, 0.0f, 12.0f));
        CC_CHECK(!isItemVisibleInViewport(Rect{252.0f, 775.0f, 920.0f, 40.0f}, vp, 0.0f, 0.0f, 12.0f));

        // Overscroll / parallax Y offset shifts an off-screen item into view and an in-view item out of view.
        CC_CHECK(isItemVisibleInViewport(Rect{252.0f, 820.0f, 920.0f, 100.0f}, vp, 0.0f, -80.0f, 12.0f));
        CC_CHECK(!isItemVisibleInViewport(Rect{252.0f, 100.0f, 920.0f, 100.0f}, vp, 0.0f, -250.0f, 12.0f));

        // Degenerate viewport must never cull.
        CC_CHECK(isItemVisibleInViewport(Rect{252.0f, 5000.0f, 920.0f, 100.0f}, Rect{0.0f, 0.0f, 0.0f, 760.0f}));
        CC_CHECK(isItemVisibleInViewport(Rect{252.0f, 5000.0f, 920.0f, 100.0f}, Rect{0.0f, 0.0f, 976.0f, 0.0f}));
    }

    // 10. TextLayoutKey equality, hashing, LRU hit/eviction/clear, and simulated multi-frame scroll culling.
    {
        const TextFormatKey fmt = makeTextFormatKey(12.5f, 400, 0, 0, 2, "Noto Sans SC (Bundled)", "zh-CN");
        const TextFormatKey fmtWrap = makeTextFormatKey(12.5f, 400, 0, 1, 2, "Noto Sans SC (Bundled)", "zh-CN");
        const TextLayoutKey k1 = makeTextLayoutKey("85%", fmt, 120.0f, 24.0f, true);
        const TextLayoutKey k1Near = makeTextLayoutKey("85%", fmt, 120.05f, 23.96f, true);
        const TextLayoutKey kDiffText = makeTextLayoutKey("86%", fmt, 120.0f, 24.0f, true);
        const TextLayoutKey kDiffTab = makeTextLayoutKey("85%", fmt, 120.0f, 24.0f, false);
        const TextLayoutKey kDiffWrap = makeTextLayoutKey("85%", fmtWrap, 120.0f, 24.0f, true);
        const TextLayoutKey kDiffW = makeTextLayoutKey("85%", fmt, 160.0f, 24.0f, true);

        TextLayoutKeyHash hasher{};
        CC_CHECK(k1 == k1Near);
        CC_CHECK(hasher(k1) == hasher(k1Near));
        CC_CHECK(!(k1 == kDiffText));
        CC_CHECK(!(k1 == kDiffTab));
        CC_CHECK(!(k1 == kDiffWrap));
        CC_CHECK(!(k1 == kDiffW));

        BoundedLruCache<TextLayoutKey, int, TextLayoutKeyHash> layoutCache(128);
        int createdLayouts = 0;
        const Rect vp{224.0f, 0.0f, 976.0f, 600.0f};
        int renderedItems = 0;
        constexpr int kTotalItems = 60;
        constexpr int kFrames = 10;
        for (int frame = 0; frame < kFrames; ++frame) {
            const float scrollY = static_cast<float>(frame * 40);
            for (int i = 0; i < kTotalItems; ++i) {
                const Rect r{252.0f, static_cast<float>(i * 70) - scrollY, 920.0f, 56.0f};
                if (!isItemVisibleInViewport(r, vp, 0.0f, 0.0f, 12.0f)) {
                    continue;
                }
                ++renderedItems;
                const TextLayoutKey lk = makeTextLayoutKey("val_" + std::to_string(i), fmt, 120.0f, 24.0f, true);
                auto* entry = layoutCache.getOrCreate(lk, [&]() -> std::optional<int> {
                    ++createdLayouts;
                    return i;
                });
                CC_CHECK(entry != nullptr && *entry == i);
            }
        }
        // Culling must skip the majority of off-screen items across the 10-frame scroll.
        CC_CHECK(renderedItems < kTotalItems * kFrames / 3);
        // Layout cache must reuse layouts across frames rather than recreating every visible item per frame.
        CC_CHECK(createdLayouts < renderedItems / 3);
        CC_CHECK(layoutCache.hits() > 0);

        // Simulated DPI / scale / device rebuild invalidation clears cache.
        layoutCache.clear();
        CC_CHECK(layoutCache.empty());
        CC_CHECK(layoutCache.find(k1) == nullptr);
    }

    std::cout << "render_cache_test PASSED\n";
    return 0;
}
