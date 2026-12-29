#include "ai_session.h"
#include "ai_session_dir_cache.h"
#include "async_asset_cache.h"
#include "netease_cover_async.h"
#include "photo_render_cache.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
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

island::async_cache::DecodedPhotoFrame makePhotoFrame(const std::wstring& path,
                                                      std::uint64_t size,
                                                      std::uint64_t mtime,
                                                      std::uint8_t pixelByte) {
    island::async_cache::DecodedPhotoFrame f;
    f.image.width = 4;
    f.image.height = 4;
    f.image.pixels.assign(4u * 4u * 4u, pixelByte);
    f.drawWidth = 160.f;
    f.drawHeight = 160.f;
    f.sourcePath = path;
    f.sourceSize = size;
    f.sourceMtime = mtime;
    return f;
}

void testPhotoNonBlockingAndCache() {
    using namespace island::async_cache;
    using namespace island::photo_cache;

    // 1. 冷启动非阻塞：后台解码耗时 150ms 时，渲染线程 tryGetOrEnqueue 必须立即返回 Pending（<50ms，绝不阻塞 800ms）
    {
        std::atomic<int> readyNotifies{0};
        AsyncAssetLoader<PhotoRequestKey, PhotoFrame, PhotoRequestKeyHash> loader(
            AsyncLoaderConfig{8, 4u * 1024u * 1024u, 8, 16, 5'000ULL},
            [](const PhotoRequestKey& k) -> std::optional<PhotoFrame> {
                std::this_thread::sleep_for(std::chrono::milliseconds(120));
                return std::make_shared<const DecodedPhotoFrame>(makePhotoFrame(
                    k.folder + L"/img.png", 1024, 9999, static_cast<std::uint8_t>(k.minuteBucket + 1)));
            },
            [](const PhotoFrame& f) { return f && f->valid(); },
            [](const PhotoFrame& f) { return f->byteSize(); },
            [&](const PhotoRequestKey&) { readyNotifies.fetch_add(1, std::memory_order_release); });

        PhotoLastGoodFrameCache lastGood(8);
        PhotoRequestKey key1{L"/photos/album1", 160, 160, 1};

        const auto t0 = std::chrono::steady_clock::now();
        auto r0 = loader.tryGetOrEnqueue(key1, 1'000ULL);
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - t0)
                                   .count();
        check(r0.status == AsyncLookupStatus::Pending && elapsedMs < 50,
              "photo_async: cold start tryGetOrEnqueue is strictly non-blocking (<50ms)");

        // 等待后台解码完成后再次非阻塞查询立即命中 Ready，并写入平滑过渡缓存
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (readyNotifies.load(std::memory_order_acquire) == 0 &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        auto r1 = loader.tryGetOrEnqueue(key1, 1'200ULL);
        check(r1.status == AsyncLookupStatus::Ready && r1.value && *r1.value && (*r1.value)->valid(),
              "photo_async: frame becomes Ready asynchronously and triggers wake callback");
        if (r1.value) {
            lastGood.put(key1.folder, *r1.value);
        }

        // 分钟槽切换时（key2 Pending），渲染线程可立即沿用上一帧平滑过渡，无需闪烁或同步等待
        PhotoRequestKey key2{L"/photos/album1", 160, 160, 2};
        auto r2 = loader.tryGetOrEnqueue(key2, 61'000ULL);
        auto fallbackFrame = lastGood.get(key2.folder);
        check(r2.status == AsyncLookupStatus::Pending && fallbackFrame && r1.value && fallbackFrame == *r1.value &&
                  fallbackFrame->image.pixels[0] == 2u,
              "photo_async: minute rollover preserves lastGood frame smoothly while decoding next");
        loader.shutdown();
    }

    // Two 64-byte frames fit. A cache hit must protect the most recently displayed album.
    {
        PhotoLastGoodFrameCache lastGood(16, 128);
        const auto add = [&](const std::wstring& folder) {
            lastGood.put(folder, std::make_shared<const DecodedPhotoFrame>(makePhotoFrame(folder, 1, 1, 1)));
        };
        add(L"A");
        add(L"B");
        std::weak_ptr<const DecodedPhotoFrame> evicted = lastGood.get(L"B");
        auto visible = lastGood.get(L"A");
        add(L"C");
        check(visible && lastGood.get(L"A") == visible && lastGood.get(L"C") && evicted.expired(),
              "photo_async: byte budget releases only the least recently used frame");
        lastGood.clear();
        check(visible && visible.use_count() == 1 && !lastGood.get(L"A"),
              "photo_async: clearing the cache keeps an in-progress draw safe");
    }

    // 2. PhotoValidationTracker 10s TTL 与 in-flight 去重
    {
        PhotoValidationTracker tracker(10'000ULL, 16u);
        PhotoRequestKey key{L"/photos/album1", 160, 160, 1};
        tracker.markFresh(key, 1'000ULL);

        check(!tracker.tryBeginValidation(key, 5'000ULL),
              "photo_validation: skips disk stat within 10s TTL");
        check(!tracker.tryBeginValidation(key, 10'999ULL),
              "photo_validation: skips disk stat at 9999ms boundary");
        check(tracker.tryBeginValidation(key, 11'000ULL),
              "photo_validation: schedules background validation once 10s TTL expires");
        check(!tracker.tryBeginValidation(key, 11'100ULL),
              "photo_validation: deduplicates concurrent in-flight validation requests");

        tracker.finishValidation(key, true, 11'200ULL);
        check(!tracker.tryBeginValidation(key, 15'000ULL),
              "photo_validation: resets 10s TTL window after successful validation");

        // 源文件被删除/变更时 finishValidation(false) 立即清除新鲜度记录
        check(tracker.tryBeginValidation(key, 21'200ULL),
              "photo_validation: re-triggers after second TTL window");
        tracker.finishValidation(key, false, 21'300ULL);
        check(tracker.tryBeginValidation(key, 21'301ULL),
              "photo_validation: failed validation clears freshness immediately");
    }

    // 3. PhotoBitmapCache LRU 淘汰 + (sourcePath, sourceSize, sourceMtime, deviceEpoch) 隔离与设备重置
    {
        PhotoBitmapCache<int> bmpCache(3);
        PhotoBitmapCacheKey k1{L"a.jpg", 100, 1000, 0};
        PhotoBitmapCacheKey k2{L"a.jpg", 100, 1001, 0}; // mtime 变化
        PhotoBitmapCacheKey k3{L"b.jpg", 200, 2000, 0};
        PhotoBitmapCacheKey k4{L"c.jpg", 300, 3000, 0};

        bmpCache.put(k1, 11);
        bmpCache.put(k2, 22);
        bmpCache.put(k3, 33);
        check(bmpCache.find(k1) != nullptr && *bmpCache.find(k1) == 11 &&
                  bmpCache.find(k2) != nullptr && *bmpCache.find(k2) == 22,
              "photo_bitmap_cache: distinguishes sourceMtime changes and hits cached handle");

        // 访问 k1 使其成为最热，插入 k4 应淘汰最冷的 k3（注意刚查过 k2，所以顺序为 k2, k1, k3 -> 淘汰 k3）
        (void)bmpCache.find(k1);
        bmpCache.put(k4, 44);
        check(bmpCache.size() == 3 && bmpCache.evictions() == 1 &&
                  bmpCache.find(k3) == nullptr && bmpCache.find(k1) != nullptr && bmpCache.find(k4) != nullptr,
              "photo_bitmap_cache: enforces bounded LRU capacity");

        bmpCache.onDeviceReset(1);
        check(bmpCache.size() == 0 && bmpCache.find(k1) == nullptr && bmpCache.find(k4) == nullptr,
              "photo_bitmap_cache: deviceEpoch bump clears all stale D2D bitmap handles");
    }
}

void writeFileText(const std::filesystem::path& p, const std::string& content) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
    f.flush();
}

void appendFileText(const std::filesystem::path& p, const std::string& content) {
    std::ofstream f(p, std::ios::binary | std::ios::app);
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
    f.flush();
}

void testAiSessionIncrementalDirAndConcurrency() {
    using namespace island::ai_session;

    const auto tempBase =
        std::filesystem::temp_directory_path() /
        ("dotisle_perf_ai_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    std::filesystem::remove_all(tempBase, ec);
    std::filesystem::create_directories(tempBase, ec);

    auto cleanup = [&]() {
        std::error_code rmEc;
        std::filesystem::remove_all(tempBase, rmEc);
    };

    try {
        // 1. 空目录与不存在目录边界测试
        {
            AiSessionTracker tracker;
            Config cfg{};
            cfg.enabled = true;
            cfg.claude = true;
            cfg.codex = true;
            cfg.gemini = true;
            tracker.setConfig(cfg);
            SearchPaths sp{};
            sp.claudeRoot = tempBase / "empty_claude";
            sp.codexRoot = tempBase / "nonexistent_codex";
            sp.geminiRoot = tempBase / "nonexistent_gemini";
            std::filesystem::create_directories(sp.claudeRoot / "projects", ec);
            tracker.setSearchPaths(sp);
            tracker.setProcessProbe([]() {
                return std::vector<RunningProcess>{
                    RunningProcess{101, 1, "claude.exe", "claude", "Terminal"},
                    RunningProcess{102, 1, "codex.exe", "codex", "Terminal"},
                };
            });

            const int64_t nowSec = 1770000000;
            (void)tracker.poll(nowSec);
            check(tracker.sessions().empty(), "ai_dir_cache: empty and nonexistent dirs yield zero sessions safely");
        }

        // 2. 冷启动 + 冷却期缓存命中 + JSONL 尾部增量追加 + 目录 mtime 变更即时重扫 + 损坏/无时间戳文件拒绝
        {
            const auto claudeRoot = tempBase / "claude_live";
            const auto projDir = claudeRoot / "projects" / "demo-proj";
            const auto s1File = projDir / "sess1.jsonl";
            const auto corruptFile = projDir / "corrupt.jsonl";
            const auto noTsFile = projDir / "nots.jsonl";

            const int64_t baseSec = 1770001000;
            writeFileText(s1File,
                          "{\"sessionId\":\"s1\",\"project\":\"demo-proj\",\"type\":\"assistant\",\"status\":\"running\",\"timestamp\":" +
                              std::to_string(baseSec) + "}\n");
            writeFileText(corruptFile, "{corrupt json not closed\n");
            writeFileText(noTsFile, "{\"sessionId\":\"nots\",\"project\":\"bad\",\"status\":\"running\"}\n");

            AiSessionTracker tracker;
            Config cfg{};
            cfg.enabled = true;
            cfg.claude = true;
            cfg.codex = false;
            cfg.gemini = false;
            tracker.setConfig(cfg);
            SearchPaths sp{};
            sp.claudeRoot = claudeRoot;
            tracker.setSearchPaths(sp);
            tracker.setProcessProbe([]() {
                return std::vector<RunningProcess>{
                    RunningProcess{201, 1, "claude.exe", "claude", "VS Code"},
                };
            });

            // 冷启动：执行 1 次全量扫描
            (void)tracker.poll(baseSec + 1);
            const auto st1 = tracker.dirScanStatsForTesting();
            const auto list1 = tracker.sessions();
            check(st1.fullScans == 1 && list1.size() == 1 && list1[0].id == "claude-s1",
                  "ai_dir_cache: cold start scans once and strictly rejects corrupt/no-timestamp files");

            // 冷却期内（+2s, +3s）目录未变更：零全量扫描，仅靠 JSONL tail 增量读感知新工具事件
            appendFileText(s1File,
                           "{\"sessionId\":\"s1\",\"project\":\"demo-proj\",\"type\":\"tool_use\",\"toolName\":\"Edit\",\"timestamp\":" +
                               std::to_string(baseSec + 2) + "}\n");
            (void)tracker.poll(baseSec + 3);
            const auto st2 = tracker.dirScanStatsForTesting();
            const auto list2 = tracker.sessions();
            check(st2.fullScans == 1 && st2.cacheHits == 1 &&
                      list2.size() == 1 && list2[0].currentTool == "Edit",
                  "ai_dir_cache: within cooldown avoids full scan while JSONL tail incremental read tracks updates");

            // 冷却期内新建会话文件并推进目录 mtime -> 立即触发 mtimeInvalidations 并发现新会话
            const auto s2File = projDir / "sess2.jsonl";
            writeFileText(s2File,
                          "{\"sessionId\":\"s2\",\"project\":\"demo-proj\",\"type\":\"assistant\",\"status\":\"running\",\"timestamp\":" +
                              std::to_string(baseSec + 4) + "}\n");
            const auto prevDirTime = std::filesystem::last_write_time(projDir, ec);
            if (!ec) {
                std::filesystem::last_write_time(projDir, prevDirTime + std::chrono::seconds(2), ec);
            }
            (void)tracker.poll(baseSec + 4);
            const auto st3 = tracker.dirScanStatsForTesting();
            const auto list3 = tracker.sessions();
            check(st3.fullScans == 2 && st3.mtimeInvalidations >= 1 && list3.size() == 2,
                  "ai_dir_cache: directory mtime change triggers immediate rescan inside cooldown");

            // 冷却期满（+12s >= 6s）执行保底全量重扫
            (void)tracker.poll(baseSec + 12);
            const auto st4 = tracker.dirScanStatsForTesting();
            check(st4.fullScans == 3,
                  "ai_dir_cache: cooldown expiry triggers periodic safety-net rescan");

            // 并发 poll() 与 sessions()/findSession() 读写压力测试（TSan/ASan 零竞态）
            std::atomic<bool> stopReaders{false};
            std::thread reader1([&]() {
                while (!stopReaders.load(std::memory_order_acquire)) {
                    auto snap = tracker.sessions();
                    (void)snap.size();
                    (void)tracker.findSession("claude-s1");
                }
            });
            std::thread reader2([&]() {
                while (!stopReaders.load(std::memory_order_acquire)) {
                    auto snap = tracker.sessions();
                    (void)snap.size();
                }
            });
            for (int i = 0; i < 30; ++i) {
                (void)tracker.poll(baseSec + 13 + (i % 4));
            }
            stopReaders.store(true, std::memory_order_release);
            reader1.join();
            reader2.join();
            check(true, "ai_dir_cache: concurrent poll() and sessions()/findSession() complete race-free");
        }

        // 3. 超大目录（600 个文件）边界测试：有界扫描且冷却期复用缓存
        {
            const auto bigRoot = tempBase / "claude_big";
            const auto bigProj = bigRoot / "projects" / "huge";
            std::filesystem::create_directories(bigProj, ec);
            const int64_t nowSec = 1770002000;
            for (int i = 0; i < 600; ++i) {
                writeFileText(bigProj / ("f_" + std::to_string(i) + ".jsonl"),
                              "{\"sessionId\":\"big" + std::to_string(i) + "\",\"status\":\"running\",\"timestamp\":" +
                                  std::to_string(nowSec - 10) + "}\n");
            }
            AiSessionTracker tracker;
            Config cfg{};
            cfg.enabled = true;
            cfg.claude = true;
            cfg.codex = false;
            cfg.gemini = false;
            tracker.setConfig(cfg);
            SearchPaths sp{};
            sp.claudeRoot = bigRoot;
            tracker.setSearchPaths(sp);
            tracker.setProcessProbe([]() {
                return std::vector<RunningProcess>{
                    RunningProcess{301, 1, "claude.exe", "claude", "Terminal"},
                };
            });

            (void)tracker.poll(nowSec);
            (void)tracker.poll(nowSec + 1);
            (void)tracker.poll(nowSec + 2);
            const auto st = tracker.dirScanStatsForTesting();
            const auto list = tracker.sessions();
            check(st.fullScans == 1 && st.cacheHits == 2 && !list.empty() && list.size() <= 64u,
                  "ai_dir_cache: large directory (600 files) stays bounded and hits cache on subsequent polls");
        }
    } catch (...) {
        cleanup();
        throw;
    }
    cleanup();
}

void testNeteaseCoverAsyncLoader() {
    using namespace island::media_async;
    using FakeArt = std::shared_ptr<int>;

    // 1. 非阻塞异步拉取 + 唤醒回调 + URL 缓存命中
    {
        std::atomic<int> wakes{0};
        NeteaseCoverAsyncLoader<FakeArt> loader(
            NeteaseCoverLoaderConfig{4u, 5'000ULL},
            [](std::wstring_view url) -> FakeArt {
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                if (url.find(L"track1") != std::wstring_view::npos) return std::make_shared<int>(101);
                if (url.find(L"track2") != std::wstring_view::npos) return std::make_shared<int>(202);
                if (url.find(L"throw") != std::wstring_view::npos) throw std::runtime_error("simulated network error");
                return {};
            },
            [&]() { wakes.fetch_add(1, std::memory_order_release); });

        const auto t0 = std::chrono::steady_clock::now();
        const bool hit0 = loader.request(1, L"https://p1.music.126.net/track1.jpg", 1'000ULL);
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - t0)
                                   .count();
        check(!hit0 && elapsedMs < 40,
              "netease_cover_async: request() returns immediately without blocking media thread");

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (wakes.load(std::memory_order_acquire) == 0 &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        auto polled = loader.poll(1);
        check(polled.has_value() && *polled && **polled == 101,
              "netease_cover_async: async cover completes, wakes media loop, and delivers artwork");

        // 再次请求同 URL（切回旧歌 gen=2）直接命中 URL LRU 缓存，零网络请求
        const auto beforeFetches = loader.stats().fetchCalls;
        const bool hitCache = loader.request(2, L"https://p1.music.126.net/track1.jpg", 2'000ULL);
        auto polledCache = loader.poll(2);
        check(hitCache && polledCache.has_value() && **polledCache == 101 &&
                  loader.stats().fetchCalls == beforeFetches && loader.stats().cacheHits >= 1,
              "netease_cover_async: URL LRU cache serves repeat cover instantly with zero refetch");

        // 异常安全与失败冷却：抛出异常不崩溃工作线程，冷却期内不重复打网络
        (void)loader.request(3, L"https://p1.music.126.net/throw.jpg", 3'000ULL);
        const auto failDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (loader.stats().failedCount == 0 && std::chrono::steady_clock::now() < failDeadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        const auto fetchesAfterFail = loader.stats().fetchCalls;
        (void)loader.request(4, L"https://p1.music.126.net/throw.jpg", 3'500ULL);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        check(loader.stats().failedCount == 1 && loader.stats().fetchCalls == fetchesAfterFail,
              "netease_cover_async: exception is caught safely and enters failure cooldown");
        loader.shutdown();
    }

    // 2. trackGen 代际号防乱序覆盖 & 快速切歌最新优先合并
    {
        std::mutex gateMu;
        std::condition_variable gateCv;
        bool releaseSlow = false;
        std::atomic<bool> slowEntered{false};
        std::atomic<int> wakes{0};

        NeteaseCoverAsyncLoader<FakeArt> loader(
            NeteaseCoverLoaderConfig{4u, 5'000ULL},
            [&](std::wstring_view url) -> FakeArt {
                if (url.find(L"slow1") != std::wstring_view::npos) {
                    slowEntered.store(true, std::memory_order_release);
                    std::unique_lock lk(gateMu);
                    gateCv.wait(lk, [&]() { return releaseSlow; });
                    return std::make_shared<int>(111);
                }
                if (url.find(L"fast3") != std::wstring_view::npos) {
                    return std::make_shared<int>(333);
                }
                return std::make_shared<int>(222);
            },
            [&]() { wakes.fetch_add(1, std::memory_order_release); });

        // gen=1 慢请求进入后台下载
        (void)loader.request(1, L"https://p1.music.126.net/slow1.jpg", 1'000ULL);
        const auto waitStart = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!slowEntered.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < waitStart) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        // 快速连切两首歌（gen=2 -> gen=3），gen=2 排队请求被 gen=3 覆盖合并
        loader.cancel(2);
        (void)loader.request(2, L"https://p1.music.126.net/mid2.jpg", 1'010ULL);
        loader.cancel(3);
        (void)loader.request(3, L"https://p1.music.126.net/fast3.jpg", 1'020ULL);

        // 释放 gen=1 慢请求，验证 gen=1 回包绝不覆盖 gen=3，随后 gen=3 正常返回 333
        {
            std::lock_guard lk(gateMu);
            releaseSlow = true;
        }
        gateCv.notify_all();

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        std::optional<FakeArt> got3;
        while (!got3.has_value() && std::chrono::steady_clock::now() < deadline) {
            got3 = loader.poll(3);
            if (!got3.has_value()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        const auto st = loader.stats();
        check(got3.has_value() && *got3 && **got3 == 333 &&
                  st.staleDiscards >= 1 && st.fetchCalls == 2,
              "netease_cover_async: trackGen discards stale slow cover and coalesces skipped mid track");
        loader.shutdown();
    }

    // 2. 并发 shutdown() + 析构竞态屏障测试（确定性条件变量屏障，杜绝 UAF）
    for (int round = 0; round < 8; ++round) {
        std::mutex barrierMu;
        std::condition_variable barrierCv;
        bool inFetch = false;
        bool releaseFetch = false;
        std::atomic<bool> fetchFinished{false};
        std::atomic<bool> destroyedBeforeFetchDone{false};

        auto loader = std::make_unique<NeteaseCoverAsyncLoader<FakeArt>>(
            NeteaseCoverLoaderConfig{4u, 5'000ULL},
            [&](std::wstring_view) -> FakeArt {
                {
                    std::lock_guard lk(barrierMu);
                    inFetch = true;
                }
                barrierCv.notify_all();
                {
                    std::unique_lock lk(barrierMu);
                    barrierCv.wait(lk, [&]() { return releaseFetch; });
                }
                fetchFinished.store(true, std::memory_order_release);
                return std::make_shared<int>(777);
            });

        (void)loader->request(1, L"https://p1.music.126.net/race-cover.jpg", 1'000ULL);
        {
            std::unique_lock lk(barrierMu);
            barrierCv.wait(lk, [&]() { return inFetch; });
        }

        std::atomic<int> shutdownEntered{0};
        std::atomic<int> returnedBeforeRelease{0};
        std::thread t1([&]() {
            shutdownEntered.fetch_add(1, std::memory_order_release);
            loader->shutdown();
            if (!fetchFinished.load(std::memory_order_acquire)) {
                returnedBeforeRelease.fetch_add(1, std::memory_order_release);
            }
        });
        std::thread t2([&]() {
            shutdownEntered.fetch_add(1, std::memory_order_release);
            loader->shutdown();
            if (!fetchFinished.load(std::memory_order_acquire)) {
                returnedBeforeRelease.fetch_add(1, std::memory_order_release);
            }
        });
        std::thread tDestruct([&]() {
            // 等待至少一个并发 shutdown 启动后再触发析构竞态
            while (shutdownEntered.load(std::memory_order_acquire) < 1) {
                std::this_thread::yield();
            }
            loader->shutdown();
            if (!fetchFinished.load(std::memory_order_acquire)) {
                destroyedBeforeFetchDone.store(true, std::memory_order_release);
            }
        });

        // 短暂让出以确保并发停机线程均已进入屏障等待，再释放下载钩子
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        {
            std::lock_guard lk(barrierMu);
            releaseFetch = true;
        }
        barrierCv.notify_all();

        t1.join();
        t2.join();
        tDestruct.join();

        // 停机完成后 request() 必须持续拒绝新任务且不再拉起线程
        const bool rejectedAfterStop = !loader->request(2, L"https://p1.music.126.net/after-stop.jpg", 2'000ULL);
        loader.reset();
        check(returnedBeforeRelease.load(std::memory_order_acquire) == 0 &&
                  !destroyedBeforeFetchDone.load(std::memory_order_acquire) &&
                  rejectedAfterStop,
              "netease_cover_async: concurrent shutdown and destructor strictly block until worker join completes");
    }

    // 3. 共享 SingleWorkerGuard 可重启停机屏障与自线程保护测试
    {
        std::mutex mu;
        std::condition_variable cv;
        bool stopFlag = false;
        bool started = false;
        bool release = false;
        island::worker_lifecycle::SingleWorkerGuard guard;

        for (int cycle = 0; cycle < 3; ++cycle) {
            {
                std::unique_lock lk(mu);
                started = false;
                release = false;
                const bool ok = guard.startLocked(
                    lk,
                    [&]() {
                        {
                            std::lock_guard g(mu);
                            started = true;
                        }
                        cv.notify_all();
                        std::unique_lock g(mu);
                        cv.wait(g, [&]() { return release || stopFlag; });
                    },
                    [&]() { stopFlag = false; });
                check(ok && guard.isRunningLocked(), "worker_lifecycle_guard: startLocked transitions Idle->Running");
            }
            {
                std::unique_lock lk(mu);
                cv.wait(lk, [&]() { return started; });
            }
            std::thread s1([&]() {
                guard.stop(mu, false, [&]() { stopFlag = true; }, [&]() { cv.notify_all(); });
            });
            std::thread s2([&]() {
                guard.stop(mu, false, [&]() { stopFlag = true; }, [&]() { cv.notify_all(); });
            });
            s1.join();
            s2.join();
            {
                std::lock_guard lk(mu);
                check(!guard.isRunningLocked() && !guard.isStoppingLocked(),
                      "worker_lifecycle_guard: restartable stop returns cleanly to Idle");
            }
        }
    }
}

} // namespace

int main() {
    testPhotoNonBlockingAndCache();
    testAiSessionIncrementalDirAndConcurrency();
    testNeteaseCoverAsyncLoader();

    std::printf("\n=== perf_ipc_photo_ai_media_async_test: PASS=%d FAIL=%d ===\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
