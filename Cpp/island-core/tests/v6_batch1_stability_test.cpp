#include "render_lifecycle.h"
#include "stability_guards.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

void expect(bool cond, const char* expr, int line) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) expect(static_cast<bool>(expr), #expr, __LINE__)

using namespace island::render_lifecycle;
using namespace island::stability_guards;

void testWucAndSurfaceModeDecoupling() {
    // 1. 主岛（无锚点）：允许 WUC，零底部偏移，保留完整岛屿几何
    const auto primary = resolveSurfaceSetupPlan(RendererSurfaceMode::PrimaryIsland, true, false, false);
    CHECK(primary.attemptWuc);
    CHECK(!primary.applyBottomHintOffset);
    CHECK(!primary.compactBottomHintMode);
    CHECK(primary.createFullIslandGeometries);
    CHECK(primary.offsetX(1.5f) == 0.f);
    CHECK(primary.offsetY(1.5f) == 0.f);

    // 2. 副屏灵动岛（共享主岛设备 anchor != nullptr）：
    //    绝不施加 -104*scale 偏移，绝不跳过 triangle/heart 等完整几何资源！
    const auto secondary = resolveSurfaceSetupPlan(RendererSurfaceMode::SecondaryIsland, true, false, true);
    CHECK(!secondary.attemptWuc);
    CHECK(!secondary.applyBottomHintOffset);
    CHECK(!secondary.compactBottomHintMode);
    CHECK(secondary.createFullIslandGeometries);
    CHECK(secondary.offsetX(1.5f) == 0.f);
    CHECK(secondary.offsetY(1.5f) == 0.f);

    // 3. 底部提示精简模式（共享主岛设备）：施加 -104/-2 偏移并启用精简模式
    const auto bottomHint = resolveSurfaceSetupPlan(RendererSurfaceMode::BottomHintCompact, true, false, true);
    CHECK(!bottomHint.attemptWuc);
    CHECK(bottomHint.applyBottomHintOffset);
    CHECK(bottomHint.compactBottomHintMode);
    CHECK(!bottomHint.createFullIslandGeometries);
    CHECK(bottomHint.offsetX(1.5f) == -156.f);
    CHECK(bottomHint.offsetY(1.5f) == -3.f);

    // 4. 离屏/布局预览：均不尝试 WUC，不施加底部偏移
    const auto preview = resolveSurfaceSetupPlan(RendererSurfaceMode::PrimaryIsland, false, true, false);
    CHECK(!preview.attemptWuc);
    CHECK(!preview.applyBottomHintOffset);
    CHECK(!preview.compactBottomHintMode);
    CHECK(preview.createFullIslandGeometries);

    // 5. CompositionSource 回退链：主岛走 WUC 导致 shared->composition == nullptr 时绝不空解引用
    CHECK(resolveCompositionSource(true, true, true) == CompositionSource::SharedResources);
    CHECK(resolveCompositionSource(false, true, true) == CompositionSource::SharedDevice);
    CHECK(resolveCompositionSource(false, false, true) == CompositionSource::OwnRetainedDevice);
    CHECK(resolveCompositionSource(false, false, false) == CompositionSource::CreateFromDxgi);
}

void testResumeRendererHardwareRebuildStateMachine() {
    // 1. 复用健康硬件设备直接成功：不重建设备、不降级 WARP
    {
        bool hasDev = true;
        bool warp = false;
        int hwCreates = 0;
        int warpCreates = 0;
        int resets = 0;
        const auto out = resumeWithHardwareRebuildAndWarpFallback(
            true,
            [&]() { return hasDev; },
            [&]() { return warp; },
            [&]() { ++hwCreates; hasDev = true; warp = false; },
            [&]() { ++warpCreates; hasDev = true; warp = true; },
            [&]() { ++resets; },
            [&]() {});
        CHECK(out == ResumeOutcome::ReusedDeviceSucceeded);
        CHECK(hwCreates == 0);
        CHECK(warpCreates == 0);
        CHECK(resets == 0);
        CHECK(!warp);
    }

    // 2. 复用陈旧硬件设备失败 -> 先重建全新硬件设备并成功，绝不锁死 forceWarp = true
    {
        bool hasDev = true;
        bool warp = false;
        int hwCreates = 0;
        int warpCreates = 0;
        int resets = 0;
        int buildCalls = 0;
        const auto out = resumeWithHardwareRebuildAndWarpFallback(
            true,
            [&]() { return hasDev; },
            [&]() { return warp; },
            [&]() { ++hwCreates; hasDev = true; warp = false; },
            [&]() { ++warpCreates; hasDev = true; warp = true; },
            [&]() { ++resets; },
            [&]() {
                ++buildCalls;
                if (buildCalls == 1) throw std::runtime_error("DXGI_ERROR_DEVICE_REMOVED");
            });
        CHECK(out == ResumeOutcome::RebuiltHardwareSucceeded);
        CHECK(hwCreates == 1);
        CHECK(warpCreates == 0);
        CHECK(resets == 1);
        CHECK(buildCalls == 2);
        CHECK(!warp);
    }

    // 3. 复用硬件失败 -> 重建全新硬件仍失败 -> 降级 WARP 成功
    {
        bool hasDev = true;
        bool warp = false;
        int hwCreates = 0;
        int warpCreates = 0;
        int resets = 0;
        int buildCalls = 0;
        const auto out = resumeWithHardwareRebuildAndWarpFallback(
            true,
            [&]() { return hasDev; },
            [&]() { return warp; },
            [&]() { ++hwCreates; hasDev = true; warp = false; },
            [&]() { ++warpCreates; hasDev = true; warp = true; },
            [&]() { ++resets; },
            [&]() {
                ++buildCalls;
                if (!warp) throw std::runtime_error("HW_FAIL");
            });
        CHECK(out == ResumeOutcome::WarpFallbackSucceeded);
        CHECK(hwCreates == 1);
        CHECK(warpCreates == 1);
        CHECK(resets == 2);
        CHECK(buildCalls == 3);
        CHECK(warp);
    }

    // 4. 首次创建全新硬件失败 -> 直接降级 WARP（不重复创建两次全新硬件）
    {
        bool hasDev = false;
        bool warp = false;
        int hwCreates = 0;
        int warpCreates = 0;
        const auto out = resumeWithHardwareRebuildAndWarpFallback(
            true,
            [&]() { return hasDev; },
            [&]() { return warp; },
            [&]() { ++hwCreates; hasDev = true; warp = false; },
            [&]() { ++warpCreates; hasDev = true; warp = true; },
            [&]() {},
            [&]() {
                if (!warp) throw std::runtime_error("FRESH_HW_FAIL");
            });
        CHECK(out == ResumeOutcome::WarpFallbackSucceeded);
        CHECK(hwCreates == 1);
        CHECK(warpCreates == 1);
        CHECK(warp);
    }

    // 5. 已处于 WARP 且失败 -> 直接抛错，不死循环
    {
        bool hasDev = true;
        bool warp = true;
        int hwCreates = 0;
        int warpCreates = 0;
        bool threw = false;
        try {
            (void)resumeWithHardwareRebuildAndWarpFallback(
                true,
                [&]() { return hasDev; },
                [&]() { return warp; },
                [&]() { ++hwCreates; },
                [&]() { ++warpCreates; },
                [&]() {},
                [&]() { throw std::runtime_error("WARP_FAIL"); });
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
        CHECK(hwCreates == 0);
        CHECK(warpCreates == 0);
    }

    // 6. 非拥有设备（共享锚点）失败 -> 直接抛错，不越权创建设备
    {
        int hwCreates = 0;
        int warpCreates = 0;
        bool threw = false;
        try {
            (void)resumeWithHardwareRebuildAndWarpFallback(
                false,
                []() { return false; },
                []() { return false; },
                [&]() { ++hwCreates; },
                [&]() { ++warpCreates; },
                []() {},
                []() { throw std::runtime_error("SHARED_FAIL"); });
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
        CHECK(hwCreates == 0);
        CHECK(warpCreates == 0);
    }
}

void testMotionPreviewColdStartNullGuard() {
    CHECK(resolveMotionPreviewRadius(2, 28.f, std::nullopt) == 28.f);
    CHECK(resolveMotionPreviewRadius(0, 16.f, std::nullopt) == 21.f);
    CHECK(resolveMotionPreviewRadius(1, 16.f, 14.f) == 14.f);
    CHECK(resolveMotionPreviewRadius(1, 16.f, 32.f) == 21.f);
    CHECK(resolveMotionPreviewRadius(0, 16.f, 0.f) == 21.f);
    CHECK(resolveMotionPreviewRadius(0, 16.f, -5.f) == 21.f);
    CHECK(resolveMotionPreviewRadius(0, 16.f, std::numeric_limits<float>::quiet_NaN()) == 21.f);
    CHECK(resolveMotionPreviewRadius(0, 16.f, std::numeric_limits<float>::infinity()) == 21.f);
}

void testYogaChildIndexCompaction() {
    struct DummyNode { int id; };
    std::vector<std::shared_ptr<DummyNode>> children{
        nullptr,
        nullptr,
        std::make_shared<DummyNode>(DummyNode{10}),
        nullptr,
        std::make_shared<DummyNode>(DummyNode{20}),
        std::make_shared<DummyNode>(DummyNode{30}),
        nullptr,
    };
    std::vector<std::pair<int, std::size_t>> visited;
    const std::size_t total = forEachNonNullChild(children, [&](const DummyNode& n, std::size_t idx) {
        visited.emplace_back(n.id, idx);
    });
    CHECK(total == 3u);
    CHECK(visited.size() == 3u);
    CHECK(visited[0].first == 10 && visited[0].second == 0u);
    CHECK(visited[1].first == 20 && visited[1].second == 1u);
    CHECK(visited[2].first == 30 && visited[2].second == 2u);

    std::vector<std::shared_ptr<DummyNode>> allNulls{nullptr, nullptr};
    CHECK(forEachNonNullChild(allNulls, [](const DummyNode&, std::size_t) {}) == 0u);
}

void testWallpaperWicDecodeGuard() {
    // 合法 4K / 8K 壁纸
    CHECK(validateWallpaperDecodeParams(4ULL * 1024ULL * 1024ULL, 3840u, 2160u, 1920u, 1080u));
    CHECK(validateWallpaperDecodeParams(island::wic_guard::kMaxWallpaperBytes, 7680u, 4320u, 1920u, 1080u));

    // 恶意像素炸弹与超大文件拦截
    CHECK(!validateWallpaperDecodeParams(0ULL, 1920u, 1080u, 1920u, 1080u));
    CHECK(!validateWallpaperDecodeParams(island::wic_guard::kMaxWallpaperBytes + 1ULL, 1920u, 1080u, 1920u, 1080u));
    CHECK(!validateWallpaperDecodeParams(1024ULL, 65535u, 65535u, 1920u, 1080u));
    CHECK(!validateWallpaperDecodeParams(1024ULL, 16385u, 100u, 1920u, 1080u));
    CHECK(!validateWallpaperDecodeParams(1024ULL, 0u, 1080u, 1920u, 1080u));
    CHECK(!validateWallpaperDecodeParams(1024ULL, 1920u, 1080u, 0u, 1080u));
    CHECK(!validateWallpaperDecodeParams(1024ULL, 1920u, 1080u, 16384u, 16384u));
}

void testPeHeaderOverflowGuards() {
    // 1. 构造合法 PE 头
    std::vector<std::uint8_t> valid(512u, 0u);
    valid[0] = 'M';
    valid[1] = 'Z';
    const std::uint32_t validPe = 0x80u;
    std::memcpy(valid.data() + 0x3Cu, &validPe, 4u);
    std::memcpy(valid.data() + validPe, "PE\0\0", 4u);
    const std::uint32_t expectedTs = 0x65A01234u;
    const std::uint32_t expectedSz = 0x00240000u;
    std::memcpy(valid.data() + validPe + 8u, &expectedTs, 4u);
    std::memcpy(valid.data() + validPe + 24u + 56u, &expectedSz, 4u);

    std::uint32_t parsedPe = 0;
    std::uint32_t ts = 0;
    std::uint32_t sz = 0;
    CHECK(validatePeHeaderOffset(valid, parsedPe));
    CHECK(parsedPe == validPe);
    CHECK(readPeU32(valid, parsedPe, 8u, ts) && ts == expectedTs);
    CHECK(readPeU32(valid, parsedPe, 24u + 56u, sz) && sz == expectedSz);

    // 2. 恶意 32 位无符号加法回绕（pe + 26 / pe + 8 / pe + 80 回绕到小偏移）
    for (const std::uint32_t maliciousPe : {0xFFFFFFF0u, 0xFFFFFFF8u, 0xFFFFFFB0u, 0xFFFFFFFFu, 0x80000000u}) {
        std::vector<std::uint8_t> bad = valid;
        std::memcpy(bad.data() + 0x3Cu, &maliciousPe, 4u);
        std::uint32_t outPe = 0xDEADu;
        CHECK(!validatePeHeaderOffset(bad, outPe));
        CHECK(outPe == 0u);
        CHECK(!isValidPeRange(bad.size(), maliciousPe, 0u, 26u));
        CHECK(!readPeU32(bad, maliciousPe, 8u, ts));
        CHECK(!readPeU32(bad, maliciousPe, 24u + 56u, sz));
    }

    // 3. 边界截断：仅差 1 字节
    std::vector<std::uint8_t> tight(0x80u + 25u, 0u);
    tight[0] = 'M';
    tight[1] = 'Z';
    std::memcpy(tight.data() + 0x3Cu, &validPe, 4u);
    std::memcpy(tight.data() + validPe, "PE\0\0", 4u);
    CHECK(!validatePeHeaderOffset(tight, parsedPe));

    // 4. 非法签名与过短文件头
    std::vector<std::uint8_t> shortBuf(0x3Fu, 0u);
    shortBuf[0] = 'M';
    shortBuf[1] = 'Z';
    CHECK(!validatePeHeaderOffset(shortBuf, parsedPe));
}

void testReversedClampUbGuards() {
    // 1. 通用 safeClamp：反转上下界与 NaN/Inf
    CHECK(safeClamp(5, 10, 2) == 5);
    CHECK(safeClamp(1, 10, 2) == 2);
    CHECK(safeClamp(15, 10, 2) == 10);
    CHECK(safeClamp(std::numeric_limits<double>::quiet_NaN(), 2.0, 10.0) == 2.0);
    CHECK(safeClamp(std::numeric_limits<float>::infinity(), 0.0f, 1.0f) == 0.0f);

    // 2. 任务栏窄屏上下界反转（tbRight - cardPx - 8*scale < tbLeft + 8*scale）
    const double narrowLeft = clampTaskbarCardLeft(50.0, 0.0, 200.0, 320.0, 1.5);
    CHECK(narrowLeft == 12.0); // minCardLeft = 0 + 8 * 1.5
    const double wideLeft = clampTaskbarCardLeft(500.0, 0.0, 1920.0, 320.0, 1.0);
    CHECK(wideLeft == 500.0);

    // 3. 温度渐变条区间（startFrac = 0.94f 时 s + 0.08f = 1.02f > 1.0f，旧代码触发 UB）
    const auto hot = clampTempGradientRange(0.94f, 0.95f);
    CHECK(hot.start == 0.94f);
    CHECK(hot.end == 1.0f);
    const auto extreme = clampTempGradientRange(2.0f, -1.0f);
    CHECK(extreme.start == 0.94f);
    CHECK(extreme.end == 1.0f);
    const auto normal = clampTempGradientRange(0.20f, 0.75f);
    CHECK(normal.start == 0.20f);
    CHECK(normal.end == 0.75f);

    // 4. 网易云滑块坐标（trackLeft >= rectRight - 2 时旧代码 left + 2 > rectRight - 1 触发 UB）
    const auto edgeSlider = clampNeteaseSliderCoords(500.0, 520.0, 200.0, 0.5, 400, 300);
    CHECK(edgeSlider.valid);
    CHECK(edgeSlider.left == 398.0);
    CHECK(edgeSlider.right == 399.0);
    CHECK(edgeSlider.x >= 1 && edgeSlider.x <= 398);
    CHECK(edgeSlider.y == 200);

    // 极小窗口保护
    const auto tinySlider = clampNeteaseSliderCoords(0.0, 10.0, 5.0, 0.5, 2, 2);
    CHECK(!tinySlider.valid);

    // 正常窗口
    const auto okSlider = clampNeteaseSliderCoords(100.0, 300.0, 250.0, 0.5, 800, 600);
    CHECK(okSlider.valid);
    CHECK(okSlider.left == 100.0);
    CHECK(okSlider.right == 300.0);
    CHECK(okSlider.x == 200);
    CHECK(okSlider.y == 250);
}

void testSigned64OverflowGuards() {
    constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();

    // 加法溢出与正常值
    CHECK(!checkedAddI64(kMax, 1).has_value());
    CHECK(!checkedAddI64(kMax, kMax).has_value());
    CHECK(!checkedAddI64(kMin, -1).has_value());
    CHECK(checkedAddI64(kMax, -1) == kMax - 1);
    CHECK(checkedAddI64(kMin, 1) == kMin + 1);
    CHECK(checkedAddI64(-16, 24) == 8);

    // 减法溢出（含减去 INT64_MIN）与正常值
    CHECK(!checkedSubI64(kMin, 1).has_value());
    CHECK(!checkedSubI64(kMin, 8).has_value());
    CHECK(!checkedSubI64(0, kMin).has_value());
    CHECK(!checkedSubI64(kMax, -1).has_value());
    CHECK(checkedSubI64(-1, kMin) == kMax);
    CHECK(checkedSubI64(kMin, kMin) == 0);

    // 取反溢出
    CHECK(!checkedNegI64(kMin).has_value());
    CHECK(checkedNegI64(kMax) == -kMax);
    CHECK(checkedNegI64(0) == 0);

    // RVA 转 int64_t 边界
    CHECK(safeRvaToI64(0x1000u) == 0x1000);
    if constexpr (sizeof(std::size_t) >= 8) {
        const std::size_t tooBig = static_cast<std::size_t>(kMax) + 1u;
        CHECK(!safeRvaToI64(tooBig).has_value());
    }
}

} // namespace

int main() {
    testWucAndSurfaceModeDecoupling();
    testResumeRendererHardwareRebuildStateMachine();
    testMotionPreviewColdStartNullGuard();
    testYogaChildIndexCompaction();
    testWallpaperWicDecodeGuard();
    testPeHeaderOverflowGuards();
    testReversedClampUbGuards();
    testSigned64OverflowGuards();

    std::printf("v6_batch1_stability_test: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
