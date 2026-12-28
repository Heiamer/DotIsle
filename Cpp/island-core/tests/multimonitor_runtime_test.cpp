#include "multimonitor_runtime_core.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int gChecks = 0;
int gFailures = 0;

void checkImpl(bool cond, const char* expr, int line) {
    ++gChecks;
    if (!cond) {
        ++gFailures;
        std::fprintf(stderr, "[FAIL] multimonitor_runtime_test.cpp:%d: %s\n", line, expr);
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

void testConstrainedIslandPlacementNoOverflow() {
    using namespace island::mm_runtime;

    const RectPx primaryMon{0, 0, 1920, 1080};
    const RectPx primaryWork{0, 0, 1920, 1040};
    const RectPx upperMon{0, -1080, 1920, 0};
    const RectPx leftMon{-1920, 0, 0, 1080};
    const RectPx rightMon{1920, 0, 3840, 1080};

    // 1. 存在正上方副屏时，禁止灵动岛顶部边界向上溢出侵入上方副屏（top >= primaryMon.top）
    {
        IslandPlacementRequest req{};
        req.workArea = primaryWork;
        req.monitorBounds = primaryMon;
        req.dpi = 144; // 150%
        req.floating = false;
        req.gap = 3.0;
        req.canvasWidth = 840.0;
        req.canvasHeight = 260.0;
        req.topOffset = 14.0;
        const std::vector<RectPx> mons{primaryMon, upperMon};
        const RectPx out = computeConstrainedIslandPlacement(req, mons);
        CHECK(out.valid());
        CHECK(out.top >= primaryMon.top);
        CHECK(out.left >= primaryWork.left);
        CHECK(out.right <= primaryWork.right);
    }

    // 2. 无正上方副屏时，单屏/最顶屏保持原有 gap - topOffset 视觉偏移（不改变单屏布局）
    {
        IslandPlacementRequest req{};
        req.workArea = primaryWork;
        req.monitorBounds = primaryMon;
        req.dpi = 96;
        req.floating = false;
        req.gap = 3.0;
        req.canvasWidth = 840.0;
        req.canvasHeight = 260.0;
        req.topOffset = 14.0;
        const std::vector<RectPx> mons{primaryMon, leftMon, rightMon};
        const RectPx out = computeConstrainedIslandPlacement(req, mons);
        CHECK(out.top == -11);
        CHECK(out.left >= primaryWork.left && out.right <= primaryWork.right);
    }

    // 3. 顶边自定义水平偏移（center=0.05 / 0.95）严格夹紧在本屏工作区内，绝不向左侧/右侧副屏溢出
    {
        IslandPlacementRequest req{};
        req.workArea = primaryWork;
        req.monitorBounds = primaryMon;
        req.dpi = 144; // 150% -> canvasW = 1260
        req.floating = false;
        req.useCustomX = true;
        req.center = 0.05;
        const std::vector<RectPx> mons{primaryMon, leftMon, rightMon};
        const RectPx leftClamped = computeConstrainedIslandPlacement(req, mons);
        CHECK(leftClamped.left == primaryWork.left);
        CHECK(leftClamped.right <= primaryWork.right);

        req.center = 0.95;
        const RectPx rightClamped = computeConstrainedIslandPlacement(req, mons);
        CHECK(rightClamped.right == primaryWork.right);
        CHECK(rightClamped.left >= primaryWork.left);
    }

    // 4. 混合 DPI（100%/125%/150%/200%）与窄屏：200% DPI 下 840*2=1680 > 1280px 窄屏时宽度安全夹紧，无溢出无 UB
    for (unsigned dpi : {96u, 120u, 144u, 192u}) {
        IslandPlacementRequest req{};
        req.workArea = {-1280, 0, 0, 720};
        req.monitorBounds = {-1280, 0, 0, 720};
        req.dpi = dpi;
        req.floating = false;
        req.useCustomX = true;
        req.center = 0.95;
        const RectPx out = computeConstrainedIslandPlacement(req);
        CHECK(out.valid());
        CHECK(out.left >= -1280);
        CHECK(out.right <= 0);
        CHECK(out.width() <= 1280);
    }
}

void testNegativeCoordDragSnapAndVerticalTaskbar() {
    using namespace island::mm_runtime;

    // 1. 左侧负坐标副屏（-1920..0, 150% DPI）中部拖拽：不得误触发 nearLeft/nearRight/nearTop
    {
        DragSnapInput in{};
        in.cursor = {-960, 500};
        in.monitorBounds = {-1920, 0, 0, 1080};
        in.workArea = {-1920, 0, 0, 1040};
        in.monitorDpi = 144;
        in.hasTaskbar = true;
        in.taskbarRect = {-1920, 1032, 0, 1080};
        in.taskbarEdge = TaskbarEdge::Bottom;
        const auto res = evaluateDragSnap(in);
        CHECK(res.valid);
        CHECK(!res.nearLeft);
        CHECK(!res.nearRight);
        CHECK(!res.nearTop);
        CHECK(!res.nearTaskbar);
        CHECK(std::abs(res.topXRatio - 0.5) < 0.01);
    }

    // 2. 左侧负坐标副屏贴左边缘（-1900）与贴右边缘（-10）精确命中
    {
        DragSnapInput in{};
        in.monitorBounds = {-1920, 0, 0, 1080};
        in.workArea = {-1920, 0, 0, 1040};
        in.monitorDpi = 120; // 125% -> edgePx = 80
        in.cursor = {-1890, 400};
        auto leftRes = evaluateDragSnap(in);
        CHECK(leftRes.valid && leftRes.nearLeft && !leftRes.nearRight);

        in.cursor = {-30, 400};
        auto rightRes = evaluateDragSnap(in);
        CHECK(rightRes.valid && rightRes.nearRight && !rightRes.nearLeft);
    }

    // 3. 上方负坐标副屏（0..-1080）中部拖拽不误触发 nearTop，贴顶（-1060）才触发
    {
        DragSnapInput in{};
        in.monitorBounds = {0, -1080, 1920, 0};
        in.workArea = {0, -1080, 1920, -40};
        in.monitorDpi = 96;
        in.cursor = {960, -500};
        auto midRes = evaluateDragSnap(in);
        CHECK(midRes.valid && !midRes.nearTop && !midRes.nearLeft && !midRes.nearRight);

        in.cursor = {960, -1050};
        auto topRes = evaluateDragSnap(in);
        CHECK(topRes.valid && topRes.nearTop);
    }

    // 4. 光标落在目标显示器之外（例如旧显示器矩形）：直接返回 valid=false，杜绝负差值假命中
    {
        DragSnapInput in{};
        in.monitorBounds = {0, 0, 1920, 1080};
        in.workArea = {0, 0, 1920, 1040};
        in.cursor = {-960, 500};
        const auto res = evaluateDragSnap(in);
        CHECK(!res.valid && !res.nearLeft && !res.nearTop && !res.nearTaskbar);
    }

    // 5. 垂直任务栏（左侧 {0,0,62,1080}）严禁触发底部任务栏全屏拖拽劫持
    {
        DragSnapInput in{};
        in.monitorBounds = {0, 0, 1920, 1080};
        in.workArea = {62, 0, 1920, 1080};
        in.monitorDpi = 96;
        in.hasTaskbar = true;
        in.taskbarRect = {0, 0, 62, 1080};
        in.taskbarEdge = TaskbarEdge::Left;
        in.cursor = {960, 540};
        const auto res = evaluateDragSnap(in);
        CHECK(res.valid);
        CHECK(!res.nearTaskbar);
    }

    // 6. 无任务栏副屏（hasTaskbar=false）底部拖过时不得产生幽灵任务栏吸附
    {
        DragSnapInput in{};
        in.monitorBounds = {1920, 0, 3840, 1080};
        in.workArea = {1920, 0, 3840, 1080};
        in.monitorDpi = 96;
        in.hasTaskbar = false;
        in.cursor = {2880, 1060};
        const auto res = evaluateDragSnap(in);
        CHECK(res.valid);
        CHECK(!res.nearTaskbar);
    }

    // 7. 自动隐藏任务栏收起态（taskbarRevealStrip=true）不得触发幽灵吸附
    {
        DragSnapInput in{};
        in.monitorBounds = {0, 0, 1920, 1080};
        in.workArea = {0, 0, 1920, 1080};
        in.monitorDpi = 96;
        in.hasTaskbar = true;
        in.taskbarRect = {0, 1078, 1920, 1126};
        in.taskbarEdge = TaskbarEdge::Bottom;
        in.taskbarRevealStrip = true;
        in.cursor = {960, 1060};
        const auto res = evaluateDragSnap(in);
        CHECK(res.valid);
        CHECK(!res.nearTaskbar);
    }
}

void testAutoHideAndMultiMonitorTaskbarOwnership() {
    using namespace island::mm_runtime;

    const RectPx topMon{0, -1080, 1920, 0};
    const RectPx botMon{0, 0, 1920, 1080};
    const std::vector<RectPx> stacked{topMon, botMon};

    // 1. 上屏底部自动隐藏任务栏向下伸出 46px 进入下屏顶部（{0, -2, 1920, 46}）：
    //    必须归属上屏（Bottom + isRevealStrip=true），绝不能被下屏误判为可见顶部任务栏（消灭幽灵遮挡）！
    {
        const RectPx autoHideFromTop{0, -2, 1920, 46};
        const auto onTop = classifyTaskbarOnMonitor(autoHideFromTop, topMon, stacked, true);
        CHECK(onTop.belongsToTarget);
        CHECK(onTop.edge == TaskbarEdge::Bottom);
        CHECK(onTop.isRevealStrip);
        CHECK(!onTop.hostEligible);

        const auto onBot = classifyTaskbarOnMonitor(autoHideFromTop, botMon, stacked, true);
        CHECK(!onBot.belongsToTarget);
        CHECK(!onBot.hostEligible);
    }

    // 2. 下屏真正可见的底部任务栏（{0, 1032, 1920, 1080}）正确归属下屏且 hostEligible=true
    {
        const RectPx visibleBot{0, 1032, 1920, 1080};
        const auto onBot = classifyTaskbarOnMonitor(visibleBot, botMon, stacked, false);
        CHECK(onBot.belongsToTarget);
        CHECK(onBot.edge == TaskbarEdge::Bottom);
        CHECK(!onBot.isRevealStrip);
        CHECK(onBot.hostEligible);

        const auto onTop = classifyTaskbarOnMonitor(visibleBot, topMon, stacked, false);
        CHECK(!onTop.belongsToTarget);
    }

    // 3. 左侧垂直任务栏归属正确，但 hostEligible=false（不允许作为水平任务栏胶囊宿主）
    {
        const RectPx leftVertical{0, 0, 62, 1080};
        const auto onBot = classifyTaskbarOnMonitor(leftVertical, botMon, stacked, false);
        CHECK(onBot.belongsToTarget);
        CHECK(onBot.edge == TaskbarEdge::Left);
        CHECK(isVerticalTaskbar(onBot.edge));
        CHECK(!onBot.hostEligible);
    }

    // 4. 开启自动隐藏时，上屏底部任务栏弹出至可见态（{0, -48, 1920, 0}）不得被下屏零重叠 revealStrip 误抢占
    {
        const RectPx poppedTopBottom{0, -48, 1920, 0};
        const auto onTop = classifyTaskbarOnMonitor(poppedTopBottom, topMon, stacked, true);
        CHECK(onTop.belongsToTarget);
        CHECK(onTop.edge == TaskbarEdge::Bottom);
        CHECK(!onTop.isRevealStrip);
        CHECK(onTop.hostEligible);

        const auto onBot = classifyTaskbarOnMonitor(poppedTopBottom, botMon, stacked, true);
        CHECK(!onBot.belongsToTarget);
        CHECK(!onBot.hostEligible);
    }
}

void testWidgetDpiAndHotplugClamping() {
    using namespace island::mm_runtime;

    // 1. Per-Monitor DPI 有效缩放（100% / 125% / 150% / 200%）
    CHECK(std::abs(computeWidgetEffectiveScale(1.0, 96) - 1.0f) < 0.001f);
    CHECK(std::abs(computeWidgetEffectiveScale(1.0, 120) - 1.25f) < 0.001f);
    CHECK(std::abs(computeWidgetEffectiveScale(1.0, 144) - 1.5f) < 0.001f);
    CHECK(std::abs(computeWidgetEffectiveScale(1.25, 192) - 2.5f) < 0.001f);

    // 2. 热插拔拔掉副屏后，原本在副屏上的小组件被安全夹紧回主屏工作区内
    const MonitorGeometry primary{1, {0, 0, 1920, 1040}, {0, 0, 1920, 1080}, 96, true};
    const MonitorGeometry leftMon{2, {-1920, 0, 0, 1040}, {-1920, 0, 0, 1080}, 144, false};
    const RectPx widgetOnRight{2200, 120, 2400, 320};
    const RectPx clamped = clampWindowRectToMonitors(widgetOnRight, std::span<const MonitorGeometry>(&primary, 1), false);
    CHECK(clamped.left >= primary.workArea.left && clamped.right <= primary.workArea.right);
    CHECK(clamped.top >= primary.workArea.top && clamped.bottom <= primary.workArea.bottom);

    // 3. 仍在线的负坐标副屏小组件必须保留在副屏上，不得错误拉回主屏
    const std::vector<MonitorGeometry> dual{primary, leftMon};
    const RectPx widgetOnLeft{-1200, 100, -1000, 300};
    const RectPx preserved = clampWindowRectToMonitors(widgetOnLeft, dual, false);
    CHECK(preserved == widgetOnLeft);
}

void testSecondaryFullscreenZOrderDetection() {
    using namespace island::mm_runtime;

    const std::uint64_t mon2Id = 2002;
    const RectPx mon2{1920, 0, 3840, 1080};

    // 1. DWM cloaked 全屏窗口（另一虚拟桌面/挂起 UWP）绝不误判为全屏
    {
        ZOrderWindowInfo cloakedFs{};
        cloakedFs.handle = 101;
        cloakedFs.monitorId = mon2Id;
        cloakedFs.visible = true;
        cloakedFs.cloaked = true;
        cloakedFs.frameBounds = mon2;
        cloakedFs.clientBounds = mon2;
        const std::vector<ZOrderWindowInfo> z{cloakedFs};
        CHECK(!evaluateMonitorFullscreenZOrder(mon2Id, mon2, std::nullopt, z, 2));
    }

    // 2. Z-order 中位于全屏视频上方的 >=200x120 置顶悬浮层（如 420x260 PiP/Discord 浮层）不得提前终止扫描
    {
        ZOrderWindowInfo topmostOverlay{};
        topmostOverlay.handle = 201;
        topmostOverlay.monitorId = mon2Id;
        topmostOverlay.visible = true;
        topmostOverlay.isTopmost = true;
        topmostOverlay.frameBounds = {2000, 100, 2420, 360}; // 420x260 >= 200x120

        ZOrderWindowInfo smallOwnedPopup{};
        smallOwnedPopup.handle = 202;
        smallOwnedPopup.monitorId = mon2Id;
        smallOwnedPopup.visible = true;
        smallOwnedPopup.isOwned = true;
        smallOwnedPopup.frameBounds = {2500, 200, 2800, 400}; // 300x200

        ZOrderWindowInfo fullscreenVideo{};
        fullscreenVideo.handle = 203;
        fullscreenVideo.monitorId = mon2Id;
        fullscreenVideo.visible = true;
        // 混合 DPI 125%/150% 取整导致 1px 误差：带 2px 容差应准确识别为全屏
        fullscreenVideo.frameBounds = {1921, 1, 3839, 1079};

        const std::vector<ZOrderWindowInfo> z{topmostOverlay, smallOwnedPopup, fullscreenVideo};
        CHECK(evaluateMonitorFullscreenZOrder(mon2Id, mon2, std::nullopt, z, 2));
    }

    // 3. 带标题栏的普通最大化窗口放在全屏视频上方，应终止扫描并返回 false（用户已切回普通窗口）
    {
        ZOrderWindowInfo normalMaximized{};
        normalMaximized.handle = 301;
        normalMaximized.monitorId = mon2Id;
        normalMaximized.visible = true;
        normalMaximized.zoomed = true;
        normalMaximized.captionedMaximized = true;
        normalMaximized.frameBounds = {1920, 0, 3840, 1040};

        ZOrderWindowInfo fullscreenBehind{};
        fullscreenBehind.handle = 302;
        fullscreenBehind.monitorId = mon2Id;
        fullscreenBehind.visible = true;
        fullscreenBehind.frameBounds = mon2;

        const std::vector<ZOrderWindowInfo> z{normalMaximized, fullscreenBehind};
        CHECK(!evaluateMonitorFullscreenZOrder(mon2Id, mon2, std::nullopt, z, 2));
    }

    // 4. 负坐标副屏上的全屏窗口（-1920..0）同样准确识别
    {
        const std::uint64_t mon3Id = 3003;
        const RectPx mon3{-1920, 0, 0, 1080};
        ZOrderWindowInfo fsLeft{};
        fsLeft.handle = 401;
        fsLeft.monitorId = mon3Id;
        fsLeft.visible = true;
        fsLeft.frameBounds = {-1920, 0, 0, 1080};
        const std::vector<ZOrderWindowInfo> z{fsLeft};
        CHECK(evaluateMonitorFullscreenZOrder(mon3Id, mon3, std::nullopt, z, 2));
    }
}

void testPerMonitorSuspensionAndRenderPacing() {
    using namespace island::mm_runtime;

    // 1. 主屏全屏隐藏 + 开启 perMonitorFullscreenHide + 副屏仍有 1 个可见灵动岛：
    //    严禁暂停媒体轮询，且必须激活副屏渲染节拍（60Hz），防止副屏冻结！
    {
        RuntimePacingInput in{};
        in.cardEnabled = true;
        in.primaryFullscreenSuppressed = true;
        in.prevPrimaryFullscreenSuppressed = true;
        in.multiMonitorEnabled = true;
        in.perMonitorFullscreenHide = true;
        in.visibleSecondaryCount = 1;
        in.mainIslandVisible = false;
        in.secondaryPlayingAnim = true;
        const auto d = evaluateRuntimePacingAndSuspension(in);
        CHECK(!d.suspendMedia);
        CHECK(d.secondaryPacingActive);
        CHECK(d.secondaryShouldAnimate);
        CHECK(d.secondaryIntervalNs == 16'666'667LL);
        CHECK(!d.smoothResumeFromFullscreen);
    }

    // 2. 主屏全屏 + 副屏也全屏（visibleSecondaryCount == 0）：
    //    全部灵动岛均隐藏，应安全挂起媒体轮询并停止渲染节拍（0 CPU 待机）
    {
        RuntimePacingInput in{};
        in.cardEnabled = true;
        in.primaryFullscreenSuppressed = true;
        in.prevPrimaryFullscreenSuppressed = true;
        in.multiMonitorEnabled = true;
        in.perMonitorFullscreenHide = true;
        in.visibleSecondaryCount = 0;
        in.mainIslandVisible = false;
        in.secondaryPlayingAnim = true;
        const auto d = evaluateRuntimePacingAndSuspension(in);
        CHECK(d.suspendMedia);
        CHECK(!d.secondaryPacingActive);
        CHECK(!d.secondaryShouldAnimate);
    }

    // 3. 主屏退出全屏（true -> false）：解除媒体挂起并触发平滑恢复标记
    {
        RuntimePacingInput in{};
        in.cardEnabled = true;
        in.primaryFullscreenSuppressed = false;
        in.prevPrimaryFullscreenSuppressed = true;
        in.multiMonitorEnabled = true;
        in.perMonitorFullscreenHide = true;
        in.visibleSecondaryCount = 1;
        in.mainIslandVisible = true;
        const auto d = evaluateRuntimePacingAndSuspension(in);
        CHECK(!d.suspendMedia);
        CHECK(!d.secondaryPacingActive);
        CHECK(d.smoothResumeFromFullscreen);
    }

    // 4. 锁屏/手动隐藏（hardSuspended）：即使有副屏配置，也必须全局挂起
    {
        RuntimePacingInput in{};
        in.sessionPaused = true;
        in.cardEnabled = true;
        in.multiMonitorEnabled = true;
        in.perMonitorFullscreenHide = true;
        in.visibleSecondaryCount = 1;
        const auto d = evaluateRuntimePacingAndSuspension(in);
        CHECK(d.suspendMedia);
        CHECK(!d.secondaryPacingActive);
    }
}

void testThreeMonitorColdStartAndTopologyRecovery() {
    using namespace island::mm_runtime;

    // 三屏冷启动：左负坐标 150% DPI + 中主屏 100% DPI + 右 200% DPI
    const MonitorGeometry leftMon{10, {-2560, 0, 0, 1400}, {-2560, 0, 0, 1440}, 144, false};
    const MonitorGeometry midPrimary{20, {0, 0, 1920, 1040}, {0, 0, 1920, 1080}, 96, true};
    const MonitorGeometry rightMon{30, {1920, 0, 5760, 2100}, {1920, 0, 5760, 2160}, 192, false};
    const std::vector<MonitorGeometry> tri{leftMon, midPrimary, rightMon};
    const std::vector<RectPx> triBounds{leftMon.monitorBounds, midPrimary.monitorBounds, rightMon.monitorBounds};

    for (const auto& mon : tri) {
        IslandPlacementRequest req{};
        req.workArea = mon.workArea;
        req.monitorBounds = mon.monitorBounds;
        req.dpi = mon.dpi;
        req.floating = false;
        req.canvasWidth = 440.0;
        req.canvasHeight = 320.0;
        req.topOffset = 10.0;
        req.gap = 3.0;
        const auto placed = computeConstrainedIslandPlacement(req, triBounds);
        CHECK(placed.valid());
        CHECK(placed.left >= mon.workArea.left && placed.right <= mon.workArea.right);
        CHECK(placed.bottom <= mon.workArea.bottom);
    }

    // 三屏冷启动/唤醒后：位于左屏与右屏的小组件保持各自原屏，不互相串屏
    const RectPx wLeft{-1800, 120, -1600, 320};
    const RectPx wRight{3200, 200, 3600, 600};
    CHECK(clampWindowRectToMonitors(wLeft, tri, false) == wLeft);
    CHECK(clampWindowRectToMonitors(wRight, tri, false) == wRight);

    // 休眠唤醒后右屏断联（退化为双屏）：右屏小组件必须安全夹回主屏，左屏保持不动
    const std::vector<MonitorGeometry> dualAfterWake{leftMon, midPrimary};
    const RectPx recoveredRight = clampWindowRectToMonitors(wRight, dualAfterWake, false);
    CHECK(recoveredRight.left >= midPrimary.workArea.left && recoveredRight.right <= midPrimary.workArea.right);
    CHECK(recoveredRight.top >= midPrimary.workArea.top && recoveredRight.bottom <= midPrimary.workArea.bottom);
    CHECK(clampWindowRectToMonitors(wLeft, dualAfterWake, false) == wLeft);
}

} // namespace

int main() {
    testConstrainedIslandPlacementNoOverflow();
    testNegativeCoordDragSnapAndVerticalTaskbar();
    testAutoHideAndMultiMonitorTaskbarOwnership();
    testWidgetDpiAndHotplugClamping();
    testSecondaryFullscreenZOrderDetection();
    testPerMonitorSuspensionAndRenderPacing();
    testThreeMonitorColdStartAndTopologyRecovery();

    if (gFailures != 0) {
        std::fprintf(stderr, "multimonitor_runtime_test: %d/%d checks FAILED\n", gFailures, gChecks);
        return 1;
    }
    std::printf("multimonitor_runtime_test: all %d checks passed\n", gChecks);
    return 0;
}
