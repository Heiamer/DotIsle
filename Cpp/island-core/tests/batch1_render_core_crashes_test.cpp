#include "render_lifecycle.h"

#ifdef DOTISLE_HAS_YOGA_FOR_TEST
#include <yoga/Yoga.h>
#endif

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

namespace rl = island::render_lifecycle;

namespace {

int gPassed = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] batch1_render_core_crashes_test.cpp:%d: %s\n", line, expr);
        std::fflush(stderr);
        std::abort();
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

// ============================================================================
// 1. 【P0】WUC 开启后副屏岛与底部提示窗空指针必崩、anchor 误分支与 resources 判空保护
// ============================================================================
void testWucSharedCompositionAndAnchorDecoupling() {
    // 1a. 副屏岛（StandardIsland）与主岛一致：允许 WUC、严禁施加 -104*scale 偏移、严禁跳过几何体初始化
    {
        const auto secondaryWin = rl::planSurfaceComposition(rl::SurfaceCompositionRole::StandardIsland, /*hasWindow=*/true);
        CHECK(secondaryWin.attemptWuc);
        CHECK(!secondaryWin.applyBottomHintOffset);
        CHECK(!secondaryWin.skipFullGeometryInit);

        const auto secondaryOffscreen = rl::planSurfaceComposition(rl::SurfaceCompositionRole::StandardIsland, /*hasWindow=*/false);
        CHECK(secondaryOffscreen.attemptWuc);
        CHECK(!secondaryOffscreen.applyBottomHintOffset);
        CHECK(!secondaryOffscreen.skipFullGeometryInit);
    }

    // 1b. 底部提示窗（BottomHint）：跳过 WUC、施加 -104*scale 偏移、窗口模式下早退精简初始化
    {
        const auto hintWin = rl::planSurfaceComposition(rl::SurfaceCompositionRole::BottomHint, /*hasWindow=*/true);
        CHECK(!hintWin.attemptWuc);
        CHECK(hintWin.applyBottomHintOffset);
        CHECK(hintWin.skipFullGeometryInit);

        const auto hintOffscreen = rl::planSurfaceComposition(rl::SurfaceCompositionRole::BottomHint, /*hasWindow=*/false);
        CHECK(!hintOffscreen.attemptWuc);
        CHECK(hintOffscreen.applyBottomHintOffset);
        CHECK(!hintOffscreen.skipFullGeometryInit);
    }

    // 1c. 主岛开启 WUC 时 shared->composition == nullptr：
    //     副屏岛 / 底部提示窗必须逐级回退到 sharedDevice->retainedDevice->composition -> own retained -> DCompositionCreateDevice，
    //     绝不能解引用空的 shared->composition！
    {
        // 主岛未开 WUC，shared->composition 非空 -> 直接复用
        CHECK(rl::resolveClassicCompositionSource(true, true, true) == rl::ClassicCompositionSource::SharedResources);

        // 主岛已开 WUC（shared->composition == nullptr），但主岛 retainedDevice->composition 非空 -> 复用主岛 retainedDevice
        CHECK(rl::resolveClassicCompositionSource(false, true, false) == rl::ClassicCompositionSource::SharedRetainedDevice);
        CHECK(rl::resolveClassicCompositionSource(false, true, true) == rl::ClassicCompositionSource::SharedRetainedDevice);

        // 共享设备无经典 DComp，自身 retainedDevice->composition 非空 -> 使用自身 retainedDevice
        CHECK(rl::resolveClassicCompositionSource(false, false, true) == rl::ClassicCompositionSource::OwnRetainedDevice);

        // 全链路均无现成 IDCompositionDevice（例如 offscreen-only 设备）-> 兜底从 dxgi 新建，绝不返回空指针
        CHECK(rl::resolveClassicCompositionSource(false, false, false) == rl::ClassicCompositionSource::CreateFromDxgi);
    }

    // 1d. Renderer::compactWidth 在 resources 为空或 frame.activity 为空时的安全回退宽度
    {
        CHECK(rl::fallbackCompactWidth(/*hasActivity=*/false, 300.f, /*dual=*/false) == 250.f);
        CHECK(rl::fallbackCompactWidth(/*hasActivity=*/false, 300.f, /*dual=*/true) == 288.f);

        // 正常宽度与极小/极大对抗输入裁剪
        CHECK(rl::fallbackCompactWidth(/*hasActivity=*/true, 260.f, /*dual=*/false) == 260.f);
        CHECK(rl::fallbackCompactWidth(/*hasActivity=*/true, 50.f, /*dual=*/false) == 140.f);
        CHECK(rl::fallbackCompactWidth(/*hasActivity=*/true, 9999.f, /*dual=*/false) == 476.f);

        // 双活动态下限 288、上限 376
        CHECK(rl::fallbackCompactWidth(/*hasActivity=*/true, 140.f, /*dual=*/true) == 288.f);
        CHECK(rl::fallbackCompactWidth(/*hasActivity=*/true, 320.f, /*dual=*/true) == 320.f);
        CHECK(rl::fallbackCompactWidth(/*hasActivity=*/true, 9999.f, /*dual=*/true) == 376.f);
    }
    ++gPassed;
}

// ============================================================================
// 2. 【P1】Yoga 空子节点连续插入下标 & 静态 FontCache 受控 COM 释放生命周期
// ============================================================================
#ifdef DOTISLE_HAS_YOGA_FOR_TEST
void testYogaSparseNullChildrenDenseInsertIndex() {
    struct TestNode {
        float width = 0.f;
        float height = 0.f;
        std::vector<std::shared_ptr<TestNode>> children;
    };

    auto makeLeaf = [](float w, float h) {
        auto n = std::make_shared<TestNode>();
        n->width = w;
        n->height = h;
        return n;
    };

    // 构造极端稀疏子节点列表：[nullptr, leafA(40x20), nullptr, nullptr, leafB(60x20), nullptr, leafC(80x20)]
    auto root = std::make_shared<TestNode>();
    root->width = 300.f;
    root->height = 100.f;
    root->children = {
        nullptr,
        makeLeaf(40.f, 20.f),
        nullptr,
        nullptr,
        makeLeaf(60.f, 20.f),
        nullptr,
        makeLeaf(80.f, 20.f),
        nullptr,
    };

    YGNodeRef ygRoot = YGNodeNew();
    YGNodeStyleSetFlexDirection(ygRoot, YGFlexDirectionRow);
    YGNodeStyleSetWidth(ygRoot, root->width);
    YGNodeStyleSetHeight(ygRoot, root->height);

    // 复现 yoga_skia_ui.cpp 修复后的连续插入计数逻辑（此前使用稀疏下标 i 会触发 Yoga 越界断言崩溃）
    size_t insertIdx = 0;
    for (size_t i = 0; i < root->children.size(); ++i) {
        if (!root->children[i]) continue;
        YGNodeRef childYg = YGNodeNew();
        YGNodeStyleSetWidth(childYg, root->children[i]->width);
        YGNodeStyleSetHeight(childYg, root->children[i]->height);
        YGNodeInsertChild(ygRoot, childYg, insertIdx++);
    }

    CHECK(insertIdx == 3);
    CHECK(YGNodeGetChildCount(ygRoot) == 3);

    YGNodeCalculateLayout(ygRoot, root->width, root->height, YGDirectionLTR);

    // 验证与 paintNodeRecursive 同构的遍历逻辑 1:1 对齐
    const size_t childCount = YGNodeGetChildCount(ygRoot);
    size_t paintIdx = 0;
    float expectedLeft = 0.f;
    for (const auto& ch : root->children) {
        if (!ch || paintIdx >= childCount) continue;
        YGNodeRef ygChild = YGNodeGetChild(ygRoot, paintIdx++);
        CHECK(ygChild != nullptr);
        CHECK(std::fabs(YGNodeLayoutGetLeft(ygChild) - expectedLeft) < 0.01f);
        CHECK(std::fabs(YGNodeLayoutGetWidth(ygChild) - ch->width) < 0.01f);
        CHECK(std::fabs(YGNodeLayoutGetHeight(ygChild) - ch->height) < 0.01f);
        expectedLeft += ch->width;
    }
    CHECK(paintIdx == 3);
    CHECK(std::fabs(expectedLeft - 180.f) < 0.01f);

    // 全部为 nullptr 的极端空容器
    YGNodeRef emptyRoot = YGNodeNew();
    std::vector<std::shared_ptr<TestNode>> allNulls{nullptr, nullptr, nullptr};
    size_t emptyInsertIdx = 0;
    for (size_t i = 0; i < allNulls.size(); ++i) {
        if (!allNulls[i]) continue;
        YGNodeInsertChild(emptyRoot, YGNodeNew(), emptyInsertIdx++);
    }
    CHECK(emptyInsertIdx == 0);
    CHECK(YGNodeGetChildCount(emptyRoot) == 0);

    YGNodeFreeRecursive(emptyRoot);
    YGNodeFreeRecursive(ygRoot);
    ++gPassed;
}
#endif

void testControlledComFontCacheShutdownLifecycle() {
    // 模拟 DirectWrite COM 生命周期：COM 激活态下允许释放，COM 反初始化后严禁再调用 COM Release
    bool comAlive = true;
    int releaseCount = 0;
    bool releasedAfterComUninit = false;

    struct FakeComObject {
        bool* comAlivePtr = nullptr;
        int* releaseCountPtr = nullptr;
        bool* violationPtr = nullptr;
        FakeComObject(bool* alive, int* count, bool* violation) noexcept
            : comAlivePtr(alive), releaseCountPtr(count), violationPtr(violation) {}
        ~FakeComObject() {
            if (comAlivePtr && !*comAlivePtr && violationPtr) {
                *violationPtr = true;
            }
            if (releaseCountPtr) {
                ++(*releaseCountPtr);
            }
        }
    };

    struct ControlledFontCache {
        std::mutex mu;
        std::shared_ptr<FakeComObject> mgr;
        std::vector<std::shared_ptr<FakeComObject>> faces;
        bool initialized = false;

        void init(bool* alive, int* count, bool* violation) {
            std::lock_guard lk(mu);
            if (initialized) return;
            initialized = true;
            mgr = std::make_shared<FakeComObject>(alive, count, violation);
            faces.push_back(std::make_shared<FakeComObject>(alive, count, violation));
        }

        void reset() noexcept {
            std::lock_guard lk(mu);
            faces.clear();
            mgr.reset();
            initialized = false;
        }
    };

    // 1. 正常退出路径：在 CoUninitialize/OleUninitialize 之前调用 reset()，全部 COM 资源安全释放
    auto cache = std::make_unique<ControlledFontCache>();
    cache->init(&comAlive, &releaseCount, &releasedAfterComUninit);
    CHECK(releaseCount == 0);
    cache->reset();
    CHECK(releaseCount == 2);
    CHECK(!releasedAfterComUninit);

    // 2. COM 反初始化后再析构空壳缓存（模拟退出阶段），不得触发任何 COM Release
    comAlive = false;
    cache.reset();
    CHECK(releaseCount == 2);
    CHECK(!releasedAfterComUninit);
    ++gPassed;
}

// ============================================================================
// 3. 【P1】std::clamp 区间倒置未定义行为 (UB) — 极窄任务栏 & 极窄网易云窗口
// ============================================================================
void testSafeClampNarrowTaskbarAndNeteaseWindow() {
    // 3a. taskbar.cpp:129 — availableWidthDp < 180 时严禁触发 std::clamp(val, 180, hi) 区间倒置 UB
    {
        CHECK(rl::clampTaskbarFullCapsuleWidthDp(250.0, 0.0) == 0.0);
        CHECK(rl::clampTaskbarFullCapsuleWidthDp(250.0, -50.0) == 0.0);
        CHECK(rl::clampTaskbarFullCapsuleWidthDp(250.0, 120.0) == 120.0);
        CHECK(rl::clampTaskbarFullCapsuleWidthDp(100.0, 179.5) == 179.5);
        // 正常区间 >= 180 保持原语义
        CHECK(rl::clampTaskbarFullCapsuleWidthDp(150.0, 300.0) == 180.0);
        CHECK(rl::clampTaskbarFullCapsuleWidthDp(250.0, 300.0) == 250.0);
        CHECK(rl::clampTaskbarFullCapsuleWidthDp(400.0, 300.0) == 300.0);
        CHECK(rl::clampTaskbarFullCapsuleWidthDp(700.0, 1000.0) == 640.0);
    }

    // 3b. taskbar.cpp:156 — 极窄任务栏（tbW < cardPx + 16*scale）时 minCardLeft <= maxCardLeft 严禁倒置 UB
    {
        // 任务栏仅宽 100px，卡片宽 404px，150% DPI -> tbRight - cardPx - 12 < tbLeft + 12
        const double leftNarrow = rl::clampTaskbarCardLeftPx(
            /*desiredCardLeft=*/50.0, /*tbLeft=*/0.0, /*tbRight=*/100.0, /*cardPx=*/606.0, /*scale=*/1.5);
        CHECK(std::fabs(leftNarrow - 12.0) < 0.001);

        // 负坐标副屏极窄任务栏
        const double negNarrow = rl::clampTaskbarCardLeftPx(
            /*desiredCardLeft=*/-2000.0, /*tbLeft=*/-1920.0, /*tbRight=*/-1800.0, /*cardPx=*/404.0, /*scale=*/1.0);
        CHECK(std::fabs(negNarrow - (-1912.0)) < 0.001);

        // 正常宽任务栏正常夹紧
        const double normalLeft = rl::clampTaskbarCardLeftPx(
            /*desiredCardLeft=*/500.0, /*tbLeft=*/0.0, /*tbRight=*/1920.0, /*cardPx=*/404.0, /*scale=*/1.0);
        CHECK(std::fabs(normalLeft - 500.0) < 0.001);

        const double normalRightClamp = rl::clampTaskbarCardLeftPx(
            /*desiredCardLeft=*/1800.0, /*tbLeft=*/0.0, /*tbRight=*/1920.0, /*cardPx=*/404.0, /*scale=*/1.0);
        CHECK(std::fabs(normalRightClamp - (1920.0 - 404.0 - 8.0)) < 0.001);
    }

    // 3c. netease_window.cpp:498 — 极窄窗口与 track->left 贴近右边界时严禁触发 std::clamp 区间倒置 UB
    {
        // 极端退化窗口（宽或高 < 4px）必须安全返回 nullopt
        CHECK(!rl::clampNeteaseSeekCoords(0.0, 10.0, 5.0, 0.5, 0, 100, 1.0).has_value());
        CHECK(!rl::clampNeteaseSeekCoords(0.0, 10.0, 5.0, 0.5, 2, 100, 1.0).has_value());
        CHECK(!rl::clampNeteaseSeekCoords(0.0, 10.0, 5.0, 0.5, 3, 100, 1.0).has_value());
        CHECK(!rl::clampNeteaseSeekCoords(0.0, 10.0, 5.0, 0.5, 100, 3, 1.0).has_value());

        // 恰好 4x4 极窄窗口 + track->left 越界（此前 rect.right - 2 == 2 -> left+2 == 4 > rect.right-1 == 3 必触发 UB！）
        const auto tiny = rl::clampNeteaseSeekCoords(999.0, -50.0, 999.0, 1.5, 4, 4, 2.0);
        CHECK(tiny.has_value());
        CHECK(tiny->left >= 0.0 && tiny->left <= 1.0);
        CHECK(tiny->right >= tiny->left + 2.0 && tiny->right <= 3.0);
        CHECK(tiny->x >= 1 && tiny->x <= 2);
        CHECK(tiny->y >= 1 && tiny->y <= 2);
        CHECK(tiny->startX == tiny->x);

        // 常见宽度 100px 但 UIA 返回的 track->left == 99.0（此前 left=98, left+2=100 > rect.right-1=99 触发 UB！）
        const auto edgeRight = rl::clampNeteaseSeekCoords(99.0, 105.0, 50.0, 0.5, 100, 80, 1.5);
        CHECK(edgeRight.has_value());
        CHECK(edgeRight->left == 97.0);
        CHECK(edgeRight->right == 99.0);
        CHECK(edgeRight->x >= 1 && edgeRight->x <= 98);
        CHECK(edgeRight->y == 50);

        // 正常宽网易云窗口：startX 缩进 16*scale 避开进度条圆角
        const auto normal = rl::clampNeteaseSeekCoords(100.0, 500.0, 720.0, 0.0, 1000, 800, 1.0);
        CHECK(normal.has_value());
        CHECK(normal->left == 100.0);
        CHECK(normal->right == 500.0);
        CHECK(normal->x == 100);
        CHECK(normal->startX == 116);
        CHECK(normal->y == 720);
    }
    ++gPassed;
}

// ============================================================================
// 4. 【P1】休眠唤醒/TDR 瞬时失败后 WARP 降级 -> 退避后重新尝试硬件恢复（不永久锁死、不紧循环）
// ============================================================================
void testWarpHardwareRecoveryBackoffAndRetry() {
    rl::HardwareRecoveryBackoff backoff;
    CHECK(backoff.shouldRetryHardware(1000));
    CHECK(!backoff.inBackoff(1000));
    CHECK(backoff.consecutiveFallbacks() == 0);

    // 1. 首次休眠唤醒/TDR 瞬时失败降级 WARP：进入 5000ms 退避窗口
    uint64_t now = 10000;
    const uint64_t retry1 = backoff.recordWarpFallback(now);
    CHECK(retry1 == 15000);
    CHECK(backoff.lastDelayMs() == 5000);
    CHECK(backoff.consecutiveFallbacks() == 1);

    // 退避窗口内绝不重试硬件（杜绝紧循环探测）
    CHECK(!backoff.shouldRetryHardware(10000));
    CHECK(backoff.inBackoff(10000));
    CHECK(!backoff.shouldRetryHardware(14999));
    CHECK(backoff.inBackoff(14999));

    // 窗口到期后允许重试硬件
    CHECK(backoff.shouldRetryHardware(15000));
    CHECK(!backoff.inBackoff(15000));

    // 2. 模拟 GPU 仍未就绪的连续失败：退避严格按 5s -> 10s -> 20s -> 40s -> 60s -> 60s 封顶增长
    const uint64_t expectedDelays[] = {10000, 20000, 40000, 60000, 60000, 60000};
    now = retry1;
    for (uint64_t expected : expectedDelays) {
        const uint64_t nextAt = backoff.recordWarpFallback(now);
        CHECK(backoff.lastDelayMs() == expected);
        CHECK(nextAt == now + expected);
        CHECK(!backoff.shouldRetryHardware(nextAt - 1));
        CHECK(backoff.shouldRetryHardware(nextAt));
        now = nextAt;
    }

    // 3. 模拟后续恢复周期中硬件重建成功：彻底脱离 WARP 并清零退避计数
    backoff.recordHardwareSuccess();
    CHECK(backoff.consecutiveFallbacks() == 0);
    CHECK(backoff.lastDelayMs() == 0);
    CHECK(backoff.shouldRetryHardware(now));
    CHECK(!backoff.inBackoff(now));

    // 再次发生偶发 TDR 时从 5000ms 重新起步，而非卡在 60000ms
    const uint64_t retryAfterRecovery = backoff.recordWarpFallback(now);
    CHECK(backoff.lastDelayMs() == 5000);
    CHECK(retryAfterRecovery == now + 5000);

    // 4. UINT64_MAX 溢出保护
    backoff.reset();
    const uint64_t nearMax = std::numeric_limits<uint64_t>::max() - 100;
    CHECK(backoff.recordWarpFallback(nearMax) == std::numeric_limits<uint64_t>::max());
    ++gPassed;
}

} // namespace

int main() {
    testWucSharedCompositionAndAnchorDecoupling();
#ifdef DOTISLE_HAS_YOGA_FOR_TEST
    testYogaSparseNullChildrenDenseInsertIndex();
#endif
    testControlledComFontCacheShutdownLifecycle();
    testSafeClampNarrowTaskbarAndNeteaseWindow();
    testWarpHardwareRecoveryBackoffAndRetry();
    std::printf("batch1_render_core_crashes_test: ALL %d TEST GROUPS PASSED\n", gPassed);
    return 0;
}
