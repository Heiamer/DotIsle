#include "async_asset_cache.h"
#include "renderer_resource_cache.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

void check(bool cond, const char* name, const char* detail = "") {
    if (cond) {
        ++g_passed;
        std::printf("[PASS] %s\n", name);
    } else {
        ++g_failed;
        std::fprintf(stderr, "[FAIL] %s%s%s\n", name, detail[0] ? ": " : "", detail);
    }
}

void testD2dResourceLruCache() {
    using namespace island::render_cache;

    // 1. 渐变画刷缓存键：稳态多帧命中率 > 95%，任一停靠点参数变化精准失效
    {
        DeviceResourceLruCache<GradientBrushCacheKey, int, GradientBrushCacheKeyHash> cache(4);

        GradientBrushCacheKey k1{};
        k1.stopCount = 3;
        k1.stops[0] = makeGradientStopKey(0.0f, 0.02f, 0.02f, 0.03f, 0.94f);
        k1.stops[1] = makeGradientStopKey(0.5f, 0.08f, 0.08f, 0.10f, 0.86f);
        k1.stops[2] = makeGradientStopKey(1.0f, 0.15f, 0.15f, 0.16f, 0.78f);

        check(cache.find(k1) == nullptr, "d2d_lru: initial gradient lookup is a miss");
        cache.put(k1, 101);

        int hitsOk = 0;
        for (int i = 0; i < 60; ++i) {
            if (auto* v = cache.find(k1); v && *v == 101) ++hitsOk;
        }
        check(hitsOk == 60 && cache.hitRate() > 0.95,
              "d2d_lru: 60 steady frames achieve >95% hit rate with zero rebuilds");

        // 变更任一 alpha 参数触发未命中并写入新条目
        GradientBrushCacheKey k2 = k1;
        k2.stops[2] = makeGradientStopKey(1.0f, 0.15f, 0.15f, 0.16f, 0.62f);
        check(cache.find(k2) == nullptr, "d2d_lru: gradient stop alpha change invalidates cache");
        cache.put(k2, 202);
        check(cache.find(k1) != nullptr && *cache.find(k1) == 101 &&
              cache.find(k2) != nullptr && *cache.find(k2) == 202,
              "d2d_lru: distinct gradient stop sets coexist independently");

        // 超过容量上限 4 时严格按 LRU 淘汰最久未用条目
        GradientBrushCacheKey k3 = k1; k3.stops[0].rBits = floatBitsNormalized(0.11f);
        GradientBrushCacheKey k4 = k1; k4.stops[0].rBits = floatBitsNormalized(0.22f);
        GradientBrushCacheKey k5 = k1; k5.stops[0].rBits = floatBitsNormalized(0.33f);
        // 先访问 k2 使其比 k1 更热，再插入 k3/k4/k5 挤出 k1
        (void)cache.find(k2);
        cache.put(k3, 303);
        cache.put(k4, 404);
        cache.put(k5, 505);
        check(cache.size() == 4 && cache.evictions() == 1 &&
              cache.find(k1) == nullptr && cache.find(k2) != nullptr && cache.find(k5) != nullptr,
              "d2d_lru: capacity upper bound enforces LRU eviction order");

        // 设备丢失 / DPI 变更触发 epoch 递增时全量清空
        cache.onDeviceReset(1);
        check(cache.size() == 0 && cache.deviceEpoch() == 1 && cache.find(k2) == nullptr,
              "d2d_lru: device reset epoch bump clears all cached resources");
    }

    // 1b. 纤薄光晕帧变透明度移出渐变缓存键，改用画刷 SetOpacity 复用缓存（防 100% 未命中与静态壳体画刷冲刷）
    {
        struct MockLinearBrush {
            int id = 0;
            float opacity = 1.0f;
            void setOpacity(float op) noexcept { opacity = std::clamp(op, 0.0f, 1.0f); }
        };
        DeviceResourceLruCache<GradientBrushCacheKey, MockLinearBrush, GradientBrushCacheKeyHash> linearCache(32);

        // 预先放入 6 个静态壳体渐变画刷
        std::vector<GradientBrushCacheKey> shellKeys;
        shellKeys.reserve(6);
        for (int s = 0; s < 6; ++s) {
            GradientBrushCacheKey sk{};
            sk.stopCount = 3;
            sk.stops[0] = makeGradientStopKey(0.0f, 0.05f * static_cast<float>(s), 0.06f, 0.08f, 0.92f);
            sk.stops[1] = makeGradientStopKey(0.5f, 0.07f * static_cast<float>(s), 0.08f, 0.11f, 0.85f);
            sk.stops[2] = makeGradientStopKey(1.0f, 0.09f * static_cast<float>(s), 0.10f, 0.14f, 0.78f);
            linearCache.put(sk, MockLinearBrush{100 + s, 1.0f});
            shellKeys.push_back(sk);
        }

        // 构造固定 alpha=1.0f 的光晕调色板键（普通层 + 提亮细丝层）
        GradientBrushCacheKey glowBaseKey{};
        glowBaseKey.stopCount = 4;
        glowBaseKey.stops[0] = makeGradientStopKey(0.00f, 0.30f, 0.60f, 1.00f, 1.0f);
        glowBaseKey.stops[1] = makeGradientStopKey(0.34f, 0.35f, 0.85f, 0.97f, 1.0f);
        glowBaseKey.stops[2] = makeGradientStopKey(0.68f, 0.61f, 0.48f, 1.00f, 1.0f);
        glowBaseKey.stops[3] = makeGradientStopKey(1.00f, 0.90f, 0.49f, 0.91f, 1.0f);

        GradientBrushCacheKey glowCrispKey = glowBaseKey;
        glowCrispKey.stops[0] = makeGradientStopKey(0.00f, 0.52f, 0.73f, 1.00f, 1.0f);

        int createdCount = 0;
        auto acquireLinear = [&](const GradientBrushCacheKey& key, float opacity = 1.0f) -> MockLinearBrush& {
            if (auto* hit = linearCache.find(key)) {
                hit->setOpacity(opacity);
                return *hit;
            }
            MockLinearBrush created{++createdCount, 1.0f};
            created.setOpacity(opacity);
            return linearCache.put(key, created);
        };

        // 模拟 120 帧连续律动光晕，每帧 5 次不同动态透明度（3 外层 + 1 内晕 + 1 细丝）
        for (int frameIdx = 0; frameIdx < 120; ++frameIdx) {
            const float pulse = 0.26f + 0.74f * (static_cast<float>(frameIdx % 40) / 39.0f);
            auto& b0 = acquireLinear(glowBaseKey, 0.065f * pulse);
            auto& b1 = acquireLinear(glowBaseKey, 0.135f * pulse);
            auto& b2 = acquireLinear(glowBaseKey, 0.260f * pulse);
            auto& b3 = acquireLinear(glowBaseKey, 0.140f * pulse);
            auto& b4 = acquireLinear(glowCrispKey, 0.560f * pulse);
            (void)b0; (void)b1; (void)b2; (void)b3; (void)b4;
        }

        // 600 次光晕调用仅新建 2 个缓存条目，命中率 > 99%，零淘汰，且全部 6 个静态壳体画刷仍保留在缓存中
        bool allShellsIntact = true;
        for (const auto& sk : shellKeys) {
            if (linearCache.find(sk) == nullptr) {
                allShellsIntact = false;
                break;
            }
        }
        check(createdCount == 2 && linearCache.evictions() == 0 && linearCache.hitRate() > 0.99 && allShellsIntact,
              "d2d_lru: orbit glow dynamic opacity reuses cached brushes with >99% hit rate and zero shell eviction");

        // 复用防串扰验证：低透明度调用后，默认 opacity=1.0f 调用必须将画刷不透明度重置为 1.0f；超界值须钳制到 [0, 1]
        auto& lowOp = acquireLinear(glowBaseKey, 0.18f);
        const float opLow = lowOp.opacity;
        auto& defaultOp = acquireLinear(glowBaseKey);
        const float opDefault = defaultOp.opacity;
        auto& clampHigh = acquireLinear(glowBaseKey, 2.5f);
        const float opHigh = clampHigh.opacity;
        auto& clampLow = acquireLinear(glowBaseKey, -0.4f);
        const float opNeg = clampLow.opacity;
        check(opLow > 0.17f && opLow < 0.19f && opDefault == 1.0f && opHigh == 1.0f && opNeg == 0.0f,
              "d2d_lru: SetOpacity resets and clamps opacity on cache reuse without cross-talk");
    }

    // 2. 环形进度弧 / 超椭圆 / 圆角裁剪 / 虚线描边键区分度与 -0.0f 规范化
    {
        const auto a1 = makeArcGeometryCacheKey(20.f, 20.f, 12.f, 45.f);
        const auto a2 = makeArcGeometryCacheKey(20.f, 20.f, 12.f, 45.f);
        const auto a3 = makeArcGeometryCacheKey(20.f, 20.f, 12.f, 46.f);
        const auto aNegZero = makeArcGeometryCacheKey(-0.0f, 0.0f, 12.f, 45.f);
        const auto aPosZero = makeArcGeometryCacheKey(0.0f, 0.0f, 12.f, 45.f);
        check(a1 == a2 && !(a1 == a3) && aNegZero == aPosZero,
              "d2d_keys: arc geometry key separates pct changes and normalizes -0.0f");

        const auto s1 = makeSquircleCacheKey(10.0f, 14.0f, 410.0f, 174.0f, 28.0f);
        const auto s2 = makeSquircleCacheKey(10.01f, 14.0f, 410.0f, 174.0f, 28.0f);
        const auto s3 = makeSquircleCacheKey(10.0f, 14.0f, 420.0f, 174.0f, 28.0f);
        check(s1 == s2 && !(s1 == s3),
              "d2d_keys: squircle key tolerates sub-0.05px jitter and invalidates on resize");

        const auto d1 = makeDashStrokeStyleCacheKey(10.f, 4.f, 2u);
        const auto d2 = makeDashStrokeStyleCacheKey(12.f, 4.f, 2u);
        check(!(d1 == d2), "d2d_keys: dash stroke style key distinguishes dash length changes");

        const auto r1 = makeRoundedRectGeoCacheKey(0.f, 0.f, 100.f, 40.f, 20.f, 20.f);
        const auto r2 = makeRoundedRectGeoCacheKey(0.f, 0.f, 100.f, 40.f, 16.f, 16.f);
        check(!(r1 == r2), "d2d_keys: rounded rect clip key distinguishes corner radius changes");
    }
}

void testSystemAccentCache() {
    using namespace island::render_cache;

    SystemAccentCache cache(30'000ULL);
    int dwmCalls = 0;
    auto fakeDwm = [&](std::uint32_t& outRgb) -> bool {
        ++dwmCalls;
        outRgb = 0xff112233u;
        return true;
    };

    // 首次查询触发一次 DWM 读取，随后 120 帧内零 DWM 调用
    const std::uint32_t first = cache.resolve(1'000ULL, 0xabcdefu, fakeDwm);
    for (int i = 0; i < 120; ++i) {
        const std::uint32_t cached = cache.resolve(1'000ULL + static_cast<std::uint64_t>(i * 16), 0xabcdefu, fakeDwm);
        if (cached != 0x112233u) {
            check(false, "accent_cache: steady frame returned unexpected rgb");
            return;
        }
    }
    check(first == 0x112233u && dwmCalls == 1 && cache.cacheHits() == 120,
          "accent_cache: 120 steady frames invoke DWM query exactly once");

    // 收到 WM_DWMCOLORIZATIONCOLORCHANGED 立即更新，且无需同步 DWM 查询
    cache.onDwmColorizationChanged(0xaa445566u, 5'000ULL);
    const std::uint32_t afterEvent = cache.resolve(5'016ULL, 0xabcdefu, fakeDwm);
    check(afterEvent == 0x445566u && dwmCalls == 1 && cache.eventUpdates() == 1,
          "accent_cache: WM_DWMCOLORIZATIONCOLORCHANGED updates immediately with zero DWM query");

    // 超过 30s 低频刷新阈值后重新查询
    const std::uint32_t afterTtl = cache.resolve(36'000ULL, 0xabcdefu, fakeDwm);
    check(afterTtl == 0x112233u && dwmCalls == 2,
          "accent_cache: low-frequency TTL expiration refreshes DWM colorization");

    // DWM 查询失败时安全降级到已有缓存或 fallback，不崩溃也不忙等
    cache.reset();
    int failCalls = 0;
    auto failingDwm = [&](std::uint32_t&) -> bool {
        ++failCalls;
        return false;
    };
    const std::uint32_t fb1 = cache.resolve(40'000ULL, 0xa9e6cdu, failingDwm);
    check(fb1 == 0xa9e6cdu && failCalls == 1,
          "accent_cache: DWM failure safely falls back without corrupting cache");
}

void testAsyncAssetLoaderAndBoundaryCases() {
    using namespace island::async_cache;

    // 1. DecodedBgraImage 尺寸与字节校验（拒绝 0x0、超大尺寸与截断像素缓冲）
    {
        DecodedBgraImage good{4, 4, std::vector<std::uint8_t>(4 * 4 * 4, 255)};
        DecodedBgraImage zeroDim{0, 4, {}};
        DecodedBgraImage hugeDim{5000, 10, std::vector<std::uint8_t>(5000 * 10 * 4, 0)};
        DecodedBgraImage truncated{4, 4, std::vector<std::uint8_t>(10, 0)};
        check(good.valid() && !zeroDim.valid() && !hugeDim.valid() && !truncated.valid(),
              "async_cache: DecodedBgraImage rejects zero, oversized, and truncated buffers");
    }

    // 2. 异步加载：首次非阻塞返回 Pending，后台解码完成后命中缓存且零重复 I/O；损坏/缺失/异常安全降级且不缓存坏句柄
    {
        std::atomic<int> loadCalls{0};
        std::atomic<int> readyCallbacks{0};
        std::mutex readyMu;
        std::condition_variable readyCv;

        AsyncLoaderConfig cfg{};
        cfg.maxCacheEntries = 2;
        cfg.maxCacheBytes = 1024 * 1024;
        cfg.failureCooldownMs = 5'000ULL;

        AsyncAssetLoader<std::wstring, DecodedBgraImage> loader(
            cfg,
            [&](const std::wstring& key) -> std::optional<DecodedBgraImage> {
                loadCalls.fetch_add(1, std::memory_order_relaxed);
                if (key == L"missing_app") {
                    return std::nullopt;
                }
                if (key == L"corrupt_img") {
                    // 返回损坏尺寸的缓冲，validator 必须拦截且不写入正向缓存
                    return DecodedBgraImage{16, 16, std::vector<std::uint8_t>(3, 0)};
                }
                if (key == L"throwing_shell") {
                    throw std::runtime_error("simulated shell COM exception");
                }
                DecodedBgraImage img;
                img.width = 4;
                img.height = 4;
                img.pixels.assign(4 * 4 * 4, static_cast<std::uint8_t>(key.size()));
                return img;
            },
            [](const DecodedBgraImage& img) { return img.valid(); },
            [](const DecodedBgraImage& img) { return img.byteSize(); },
            [&](const std::wstring&) {
                readyCallbacks.fetch_add(1, std::memory_order_relaxed);
                std::lock_guard lk(readyMu);
                readyCv.notify_all();
            });

        const auto r0 = loader.tryGetOrEnqueue(L"app.alpha", 1000ULL);
        check(r0.status == AsyncLookupStatus::Pending && !r0.value.has_value(),
              "async_loader: first request is non-blocking Pending");

        // 并发期间重复请求同一键不重复入队
        const auto rDup = loader.tryGetOrEnqueue(L"app.alpha", 1001ULL);
        check(rDup.status == AsyncLookupStatus::Pending || rDup.status == AsyncLookupStatus::Ready,
              "async_loader: in-flight duplicate request does not block");

        {
            std::unique_lock lk(readyMu);
            readyCv.wait_for(lk, std::chrono::seconds(3), [&]() {
                return readyCallbacks.load(std::memory_order_relaxed) >= 1;
            });
        }

        const auto rHit = loader.tryGetOrEnqueue(L"app.alpha", 1050ULL);
        const auto rHit2 = loader.tryGetOrEnqueue(L"app.alpha", 1060ULL);
        check(rHit.status == AsyncLookupStatus::Ready && rHit.value.has_value() && rHit.value->valid() &&
              rHit2.status == AsyncLookupStatus::Ready && loadCalls.load() == 1,
              "async_loader: completed item serves subsequent hits with zero repeated I/O");

        // 缺失 / 损坏 / 抛异常 均安全降级、工作线程存活、且不污染正向 LRU 缓存
        (void)loader.tryGetOrEnqueue(L"missing_app", 1100ULL);
        (void)loader.tryGetOrEnqueue(L"corrupt_img", 1100ULL);
        (void)loader.tryGetOrEnqueue(L"throwing_shell", 1100ULL);
        (void)loader.tryGetOrEnqueue(L"app.beta", 1100ULL);

        {
            std::unique_lock lk(readyMu);
            readyCv.wait_for(lk, std::chrono::seconds(3), [&]() {
                return readyCallbacks.load(std::memory_order_relaxed) >= 2;
            });
        }

        const auto st = loader.stats();
        check(st.jobsFailed == 3 && st.cachedEntries == 2 &&
              !loader.peek(L"missing_app").has_value() &&
              !loader.peek(L"corrupt_img").has_value() &&
              !loader.peek(L"throwing_shell").has_value() &&
              loader.peek(L"app.beta").has_value(),
              "async_loader: missing/corrupt/throwing loads never cache bad handles and worker stays alive");

        // 负向冷却期内重复请求不再触发后台 I/O
        const int loadsBeforeCooldownCheck = loadCalls.load();
        const auto rCool = loader.tryGetOrEnqueue(L"corrupt_img", 1200ULL);
        check(rCool.status == AsyncLookupStatus::FailedCooldown && loadCalls.load() == loadsBeforeCooldownCheck,
              "async_loader: failed key stays in cooldown without spinning background worker");

        // 容量上限 2：插入第 3 个有效图标后 LRU 淘汰最旧项
        (void)loader.tryGetOrEnqueue(L"app.gamma", 1300ULL);
        {
            std::unique_lock lk(readyMu);
            readyCv.wait_for(lk, std::chrono::seconds(3), [&]() {
                return readyCallbacks.load(std::memory_order_relaxed) >= 3;
            });
        }
        check(loader.stats().cachedEntries == 2 && loader.peek(L"app.gamma").has_value(),
              "async_loader: positive LRU cache enforces bounded entry count");

        loader.shutdown();
    }

    // 3. 多线程并发读写 + 关闭安全（ASan / UBSan / TSan 竞态压测）
    {
        AsyncLoaderConfig cfg{};
        cfg.maxCacheEntries = 8;
        cfg.maxQueueDepth = 32;
        cfg.failureCooldownMs = 50ULL;

        AsyncAssetLoader<PhotoRequestKey, DecodedPhotoFrame, PhotoRequestKeyHash> photoLoader(
            cfg,
            [](const PhotoRequestKey& k) -> std::optional<DecodedPhotoFrame> {
                if (k.folder == L"/empty_dir") return std::nullopt;
                DecodedPhotoFrame f;
                f.image.width = 8;
                f.image.height = 8;
                f.image.pixels.assign(8 * 8 * 4, 0x80u);
                f.drawWidth = static_cast<float>(k.targetW);
                f.drawHeight = static_cast<float>(k.targetH);
                return f;
            },
            [](const DecodedPhotoFrame& f) { return f.valid(); },
            [](const DecodedPhotoFrame& f) { return f.byteSize(); });

        std::vector<std::thread> readers;
        for (int t = 0; t < 4; ++t) {
            readers.emplace_back([&, t]() {
                for (int i = 0; i < 60; ++i) {
                    PhotoRequestKey key{
                        (i % 7 == 0) ? L"/empty_dir" : (L"/photos_" + std::to_wstring((t + i) % 6)),
                        164u,
                        164u,
                        static_cast<std::uint64_t>(i % 3),
                    };
                    (void)photoLoader.tryGetOrEnqueue(key, static_cast<std::uint64_t>(1000 + i));
                }
            });
        }
        for (auto& th : readers) th.join();
        photoLoader.shutdown();
        check(photoLoader.stats().cachedEntries <= 8,
              "async_loader: concurrent multi-thread photo requests are race-free and bounded");
    }

    // 4. PhotoFolderCatalogCache TTL 失效与扩展名过滤
    {
        PhotoFolderCatalogCache catalog(2, 60'000ULL);
        catalog.put(L"C:\\Photos", {L"a.jpg", L"b.png"}, 1'000ULL);
        check(catalog.getValid(L"C:\\Photos", 30'000ULL).has_value() &&
              !catalog.getValid(L"C:\\Photos", 61'000ULL).has_value(),
              "photo_catalog: folder listing respects TTL expiration");
        check(isSupportedPhotoExtension(L".JPG") && isSupportedPhotoExtension(L".jpeg") &&
              isSupportedPhotoExtension(L".png") && isSupportedPhotoExtension(L".BMP") &&
              !isSupportedPhotoExtension(L".exe") && !isSupportedPhotoExtension(L".txt"),
              "photo_catalog: supported extension filter matches jpg/jpeg/png/bmp case-insensitively");
        catalog.erase(L"C:\\Photos");
        check(!catalog.getValid(L"C:\\Photos", 30'000ULL).has_value(),
              "photo_catalog: erase drops a cached folder listing immediately");
    }

    {
        AsyncLoaderConfig cfg{};
        cfg.maxCacheBytes = 4;
        AsyncAssetLoader<int, int> loader(cfg,
            [](int key) { return key; }, [](int) { return true; }, [](int) { return 8u; });
        (void)loader.tryGetOrEnqueue(1, 0);
        const auto over = loader.waitFor(1, 2000);
        check(over.status == AsyncLookupStatus::FailedCooldown && loader.stats().jobsCompleted == 0,
              "async_loader: over-budget frames do not trigger a redraw/reload loop");
        loader.shutdown();
        check(loader.stats().negativeEntries == 0, "async_loader: shutdown drops negative cache");
    }

    // 5. waitFor 等到后台完成；shutdown 之后 ensureRunning 可再次加载
    {
        AsyncLoaderConfig cfg{};
        cfg.maxCacheEntries = 2;
        cfg.failureCooldownMs = 50ULL;
        AsyncAssetLoader<std::wstring, DecodedBgraImage> loader(
            cfg,
            [](const std::wstring&) -> std::optional<DecodedBgraImage> {
                DecodedBgraImage img;
                img.width = 2;
                img.height = 2;
                img.pixels.assign(2 * 2 * 4, 0x7fu);
                return img;
            },
            [](const DecodedBgraImage& img) { return img.valid(); },
            [](const DecodedBgraImage& img) { return img.byteSize(); });

        const auto pending = loader.tryGetOrEnqueue(L"wait.icon", 1000ULL);
        check(pending.status == AsyncLookupStatus::Pending || pending.status == AsyncLookupStatus::Ready,
              "async_loader: waitFor setup request accepted");
        const auto waited = loader.waitFor(L"wait.icon", 2000ULL);
        check(waited.status == AsyncLookupStatus::Ready && waited.value.has_value() && waited.value->valid(),
              "async_loader: waitFor returns Ready after background decode");

        loader.shutdown();
        check(loader.stats().cachedBytes == 0 && !loader.peek(L"wait.icon"),
              "async_loader: shutdown releases decoded pixels before restart");
        const auto stopped = loader.tryGetOrEnqueue(L"after.stop", 1100ULL);
        check(stopped.status == AsyncLookupStatus::Pending && !loader.peek(L"after.stop").has_value(),
              "async_loader: stopped loader does not start a new decode");
        loader.ensureRunning();
        (void)loader.tryGetOrEnqueue(L"after.stop", 1200ULL);
        const auto restarted = loader.waitFor(L"after.stop", 2000ULL);
        check(restarted.status == AsyncLookupStatus::Ready && restarted.value.has_value(),
              "async_loader: ensureRunning restarts worker after shutdown");
        loader.shutdown();
    }

    // 6. Batch 7 Item 12：统一单调时钟源（ClockFn 注入）、waitFor 过期负缓存清理与 failureCooldownMs=0
    {
        std::atomic<std::uint64_t> fakeClock{500'000ULL};
        std::atomic<int> attempts{0};
        AsyncLoaderConfig cfg{};
        cfg.maxCacheEntries = 4;
        cfg.failureCooldownMs = 1'000ULL;

        AsyncAssetLoader<std::wstring, int> loader(
            cfg,
            [&](const std::wstring&) -> std::optional<int> {
                const int n = attempts.fetch_add(1, std::memory_order_relaxed) + 1;
                if (n == 1) return std::nullopt; // 首次失败进入冷却
                return 42;
            },
            [](int v) { return v > 0; },
            [](int) -> std::size_t { return sizeof(int); },
            {},
            {},
            {},
            [&]() { return fakeClock.load(std::memory_order_relaxed); });

        // 1-arg tryGetOrEnqueue 与 worker 共享同一 fakeClock，不再与外部 GetTickCount64() 混用
        (void)loader.tryGetOrEnqueue(L"flaky.key");
        const auto failRes = loader.waitFor(L"flaky.key", 2000ULL);
        check(failRes.status == AsyncLookupStatus::FailedCooldown && attempts.load() == 1,
              "async_loader: unified clock enters FailedCooldown immediately after failure");

        // 冷却期内即使通过兼容 2-arg 传入截然不同的旧时钟值（如 10ULL），也不得提前击穿冷却
        fakeClock.store(500'500ULL, std::memory_order_relaxed);
        const auto stillCool = loader.tryGetOrEnqueue(L"flaky.key", 10ULL);
        check(stillCool.status == AsyncLookupStatus::FailedCooldown && attempts.load() == 1,
              "async_loader: cooldown honors internal steady clock regardless of legacy caller timestamp");

        // 推进时钟跨过 1000ms 冷却期：waitFor 应自动清除过期负缓存并立即返回 Pending（而非误报 FailedCooldown 或白等 2s）
        fakeClock.store(501'500ULL, std::memory_order_relaxed);
        const auto expiredWait = loader.waitFor(L"flaky.key", 2000ULL);
        check(expiredWait.status == AsyncLookupStatus::Pending && loader.stats().negativeEntries == 0,
              "async_loader: waitFor evicts expired negative entry and returns Pending immediately");

        // 再次入队并成功恢复
        (void)loader.tryGetOrEnqueue(L"flaky.key");
        const auto recovered = loader.waitFor(L"flaky.key", 2000ULL);
        check(recovered.status == AsyncLookupStatus::Ready && recovered.value.has_value() && *recovered.value == 42,
              "async_loader: key recovers cleanly after cooldown expiry");
        loader.shutdown();
    }

    // 7. failureCooldownMs == 0 不写入负缓存，可立即重试
    {
        std::atomic<int> attempts{0};
        AsyncLoaderConfig cfg{};
        cfg.maxCacheEntries = 2;
        cfg.failureCooldownMs = 0ULL;

        AsyncAssetLoader<int, int> loader(
            cfg,
            [&](int) -> std::optional<int> {
                return attempts.fetch_add(1, std::memory_order_relaxed) == 0 ? std::nullopt : std::optional<int>(7);
            },
            [](int v) { return v > 0; },
            [](int) -> std::size_t { return sizeof(int); });

        (void)loader.tryGetOrEnqueue(9);
        const auto first = loader.waitFor(9, 2000ULL);
        check(first.status == AsyncLookupStatus::Pending && loader.stats().negativeEntries == 0,
              "async_loader: zero failureCooldownMs skips negative cache");
        (void)loader.tryGetOrEnqueue(9);
        const auto second = loader.waitFor(9, 2000ULL);
        check(second.status == AsyncLookupStatus::Ready && second.value.has_value() && *second.value == 7,
              "async_loader: zero failureCooldownMs allows immediate retry");
        loader.shutdown();
    }
}

} // namespace

int main() {
    testD2dResourceLruCache();
    testSystemAccentCache();
    testAsyncAssetLoaderAndBoundaryCases();
    std::printf("\nSummary: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
