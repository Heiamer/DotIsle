#include "multimonitor_runtime_core.h"
#include "multi_monitor_fullscreen_cache.h"
#include "host_idle_scheduler.h"

#include <cmath>
#include <cstdio>
#include <string>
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

void testTaskbarFallbackAndTopTaskbarDragSnap() {
    using namespace island::mm_runtime;

    // 1. 强类型 TaskbarPlacementStatus 与主岛防黑洞回退决策
    CHECK(isTaskbarHostSupported(true, TaskbarEdge::Bottom, false));
    CHECK(isTaskbarHostSupported(true, TaskbarEdge::Top, false));
    CHECK(!isTaskbarHostSupported(false, TaskbarEdge::Bottom, false)); // 无任务栏副屏
    CHECK(!isTaskbarHostSupported(true, TaskbarEdge::Left, false));
    CHECK(!isTaskbarHostSupported(true, TaskbarEdge::Right, false));
    CHECK(!isTaskbarHostSupported(true, TaskbarEdge::Bottom, true));  // 自动隐藏收起态唤起条
    CHECK(isTaskbarHostSupported(true, TaskbarEdge::Bottom, false));  // 自动隐藏弹出态

    {
        MainIslandTaskbarFallbackInput in{};
        in.taskbarModeEnabled = true;
        in.placementStatus = TaskbarPlacementStatus::Mounted;
        CHECK(shouldHideMainIslandForTaskbar(in));

        in.placementStatus = TaskbarPlacementStatus::SpaceHidden;
        CHECK(shouldHideMainIslandForTaskbar(in));

        // 无任务栏副屏 / 垂直任务栏 / 自动隐藏收起态 / 创建失败 -> 必须由顶部主岛接管，严禁双岛黑洞
        in.placementStatus = TaskbarPlacementStatus::UnsupportedHost;
        CHECK(!shouldHideMainIslandForTaskbar(in));

        in.placementStatus = TaskbarPlacementStatus::CreateFailed;
        CHECK(!shouldHideMainIslandForTaskbar(in));

        // 真正被全屏或空闲压制时，主岛保持隐藏
        in.placementStatus = TaskbarPlacementStatus::UnsupportedHost;
        in.taskbarFullscreenSuppressed = true;
        CHECK(shouldHideMainIslandForTaskbar(in));

        in.taskbarFullscreenSuppressed = false;
        in.taskbarIdleHidden = true;
        CHECK(shouldHideMainIslandForTaskbar(in));

        // 顶部通知/文件暂存架/顶部拖拽预览期间主岛绝不隐藏
        in.placementStatus = TaskbarPlacementStatus::Mounted;
        in.isNoticeCard = true;
        CHECK(!shouldHideMainIslandForTaskbar(in));
        in.isNoticeCard = false;
        in.shelfForceShow = true;
        CHECK(!shouldHideMainIslandForTaskbar(in));
        in.shelfForceShow = false;
        in.snapPreviewTop = true;
        CHECK(!shouldHideMainIslandForTaskbar(in));
    }

    // 2. WM_SETTINGCHANGE(L"TraySettings") 精确识别
    CHECK(isTaskbarLayoutSettingChange(L"TraySettings"));
    CHECK(!isTaskbarLayoutSettingChange(L"UserPreferencesMask"));
    CHECK(!isTaskbarLayoutSettingChange(L""));

    // 3. 顶部任务栏拖拽吸附（含负坐标副屏与 150% DPI）及水平拖动防误脱离仲裁
    {
        DragSnapInput in{};
        in.monitorBounds = {-1920, 0, 0, 1080};
        in.workArea = {-1920, 48, 0, 1080};
        in.monitorDpi = 144; // 150%
        in.hasTaskbar = true;
        in.taskbarRect = {-1920, 0, 0, 48};
        in.taskbarEdge = TaskbarEdge::Top;
        in.cursor = {-960, 24};
        const auto snapFromOutside = evaluateDragSnap(in);
        CHECK(snapFromOutside.valid);
        CHECK(snapFromOutside.nearTaskbar);
        CHECK(!snapFromOutside.nearTop); // 顶部任务栏优先，不与顶部灵动岛冲突
        CHECK(std::abs(snapFromOutside.taskbarPosPct - 50.0) < 0.5);

        // 从顶部任务栏内部水平拖动调整位置：不误触发 nearTop
        in.draggingFromTopTaskbar = true;
        in.cursor = {-1440, 20};
        const auto dragInsideTopTb = evaluateDragSnap(in);
        CHECK(dragInsideTopTb.valid);
        CHECK(dragInsideTopTb.nearTaskbar);
        CHECK(!dragInsideTopTb.nearTop);
        CHECK(std::abs(dragInsideTopTb.taskbarPosPct - 25.0) < 0.5);

        // 从顶部任务栏向下拉出脱离带（150% DPI 下 48 + 56*1.5 = 132px）：
        // y=160 落入脱离转顶部主岛带（!nearTaskbar && nearTop）；y=300 完全离开顶部热区（!nearTaskbar && !nearTop）
        in.cursor = {-960, 160};
        const auto pullDownToTop = evaluateDragSnap(in);
        CHECK(pullDownToTop.valid);
        CHECK(!pullDownToTop.nearTaskbar);
        CHECK(pullDownToTop.nearTop);

        in.cursor = {-960, 300};
        const auto pullDownFar = evaluateDragSnap(in);
        CHECK(pullDownFar.valid);
        CHECK(!pullDownFar.nearTaskbar);
        CHECK(!pullDownFar.nearTop);
    }
}

void testMultiMonitorFullscreenZOrderBaselineAndHookPool() {
    using namespace island::mm_runtime;
    using namespace island::fullscreen;

    const std::uint64_t mon1Id = 1001;
    const std::uint64_t mon2Id = 2002;
    const std::uint64_t mon3Id = 3003;
    const RectPx mon1{0, 0, 1920, 1080};
    const RectPx mon2{-1920, 0, 0, 1080}; // 左侧负坐标副屏
    const RectPx mon3{1920, 0, 3840, 1080};

    // 1. 冷启动主屏持有焦点、负坐标副屏已有无边框全屏窗口 -> Z-order 基线扫描立即抑制副屏
    {
        MultiMonitorFullscreenCache cache;
        std::vector<MonitorDescriptor> targets{
            {mon1Id, L"DISPLAY1", Rect{mon1.left, mon1.top, mon1.right, mon1.bottom}},
            {mon2Id, L"DISPLAY2", Rect{mon2.left, mon2.top, mon2.right, mon2.bottom}},
            {mon3Id, L"DISPLAY3", Rect{mon3.left, mon3.top, mon3.right, mon3.bottom}},
        };

        WindowSnapshot fg{};
        fg.handle = 0x1111;
        fg.exists = true;
        fg.visible = true;
        fg.monitor = mon1Id;
        fg.bounds = Rect{100, 100, 1200, 800};

        ZOrderWindowInfo mon2Fs{};
        mon2Fs.handle = 0x2222;
        mon2Fs.monitorId = mon2Id;
        mon2Fs.visible = true;
        mon2Fs.frameBounds = mon2;

        ZOrderWindowInfo mon3Fs{};
        mon3Fs.handle = 0x3333;
        mon3Fs.monitorId = mon3Id;
        mon3Fs.visible = true;
        mon3Fs.frameBounds = mon3;

        auto snapshotFn = [&](WindowHandle h) -> WindowSnapshot {
            WindowSnapshot s{};
            s.handle = h;
            if (h == 0x2222) {
                s.exists = true;
                s.visible = true;
                s.monitor = mon2Id;
                s.bounds = Rect{mon2.left, mon2.top, mon2.right, mon2.bottom};
            } else if (h == 0x3333) {
                s.exists = true;
                s.visible = true;
                s.monitor = mon3Id;
                s.bounds = Rect{mon3.left, mon3.top, mon3.right, mon3.bottom};
            }
            return s;
        };

        const std::vector<ZOrderWindowInfo> baseline{mon2Fs, mon3Fs};
        cache.refresh(targets, fg, true, snapshotFn, 2, baseline);

        CHECK(!cache.isFullscreen(mon1Id));
        CHECK(cache.isFullscreen(mon2Id));
        CHECK(cache.isFullscreen(mon3Id));
        CHECK(cache.queryByMonitor(mon2Id).reason == TransitionReason::EnteredFromZOrderBaseline);
        CHECK(cache.queryByMonitor(mon2Id).triggerWindow == 0x2222);

        const auto activeTriggers = cache.activeTriggerWindows(0x1111);
        CHECK(activeTriggers.size() == 2);
        CHECK((activeTriggers[0] == 0x2222 && activeTriggers[1] == 0x3333) ||
              (activeTriggers[0] == 0x3333 && activeTriggers[1] == 0x2222));

        // 多窗口作用域事件过滤器应放行全部活跃触发窗口并拒绝无关窗口
        CHECK(island::host_idle::shouldAcceptScopedFullscreenEvent(0x2222, 0, 0, activeTriggers));
        CHECK(island::host_idle::shouldAcceptScopedFullscreenEvent(0x3333, 0, 0, activeTriggers));
        CHECK(!island::host_idle::shouldAcceptScopedFullscreenEvent(0x9999, 0, 0, activeTriggers));

        // clear() 后再次 refresh 带入基线，立即恢复副屏全屏状态
        cache.clear();
        CHECK(!cache.isFullscreen(mon2Id));
        cache.refresh(targets, fg, true, snapshotFn, 2, baseline);
        CHECK(cache.isFullscreen(mon2Id));
        CHECK(cache.isFullscreen(mon3Id));
    }

    // 2. 副屏全屏上方覆盖 >=50% 普通窗口 -> findMonitorFullscreenZOrderTrigger 返回 nullopt，不误隐藏
    {
        ZOrderWindowInfo normalLarge{};
        normalLarge.handle = 0x4444;
        normalLarge.monitorId = mon2Id;
        normalLarge.visible = true;
        normalLarge.frameBounds = {-1920, 0, -400, 900}; // >50% 面积

        ZOrderWindowInfo fsBehind{};
        fsBehind.handle = 0x2222;
        fsBehind.monitorId = mon2Id;
        fsBehind.visible = true;
        fsBehind.frameBounds = mon2;

        const std::vector<ZOrderWindowInfo> z{normalLarge, fsBehind};
        CHECK(!findMonitorFullscreenZOrderTrigger(mon2Id, mon2, std::nullopt, z, 2).has_value());
    }

    // 3. 多触发窗口 WinEvent 钩子池差分与 (pid, tid) 去重
    {
        // 同进程同线程的 2 个全屏窗口合并为 1 条钩子；不同线程保留独立钩子；忽略本进程
        const std::vector<HookTargetDescriptor> desired{
            {0x1111, 100, 1}, // 本进程 -> 忽略
            {0x2222, 200, 10},
            {0x2223, 200, 10}, // 与 0x2222 同 (pid, tid) -> 去重
            {0x3333, 300, 20},
        };
        const auto diff1 = planFullscreenHookPoolDiff(desired, {}, 100);
        CHECK(diff1.toRemove.empty());
        CHECK(diff1.toAdd.size() == 2);

        // 单屏退出全屏（0x3333 消失）：仅卸载 (300, 20)，保留 (200, 10)
        const std::vector<HookTargetKey> current{{200, 10}, {300, 20}};
        const std::vector<HookTargetDescriptor> afterExit{{0x2222, 200, 10}};
        const auto diff2 = planFullscreenHookPoolDiff(afterExit, current, 100);
        CHECK(diff2.toAdd.empty());
        CHECK(diff2.toRemove.size() == 1);
        CHECK(diff2.toRemove[0].pid == 300 && diff2.toRemove[0].tid == 20);
    }
}

void testSecondaryDpiAndCrossMonitorSideDockPayload() {
    using namespace island::mm_runtime;

    // 1. 副屏 DPI 变化重建判定
    CHECK(shouldRebuildSecondaryForDpi(96, 144, false));
    CHECK(shouldRebuildSecondaryForDpi(144, 192, false));
    CHECK(!shouldRebuildSecondaryForDpi(144, 144, false));
    CHECK(shouldRebuildSecondaryForDpi(144, 144, true)); // WM_DPICHANGED 脏标记强制触发重建

    // 2. SideDock 实时多屏混合 DPI（96/144/192）与负坐标钳位
    for (unsigned dpi : {96u, 144u, 192u}) {
        SideDockDragClampInput in{};
        in.cursorY = -1070; // 拖到负坐标显示器极顶部
        in.dragDownY = -500;
        in.dragStartWinY = -600;
        in.workArea = {-1920, -1080, 0, -40};
        in.monitorDpi = dpi;
        in.capsuleHeightDp = 168.0f;
        in.lockedCapYDp = 46.0f;
        in.safeMarginDp = 14.0f;
        const auto topOut = computeSideDockDragClamp(in);
        CHECK(topOut.valid);
        CHECK(topOut.liveYRatio >= 0.0 && topOut.liveYRatio <= 1.0);

        in.cursorY = -20; // 拖到极底部
        const auto botOut = computeSideDockDragClamp(in);
        CHECK(botOut.valid);
        CHECK(botOut.liveYRatio >= topOut.liveYRatio);
        CHECK(botOut.liveYRatio <= 1.0);
    }

    // 3. 跨屏吸附命令载荷编解码（向后兼容无显示器 ID 的旧格式）
    {
        const auto encoded = encodeDockCommandPayload(L"Left", L"\\\\.\\DISPLAY2");
        const auto parsed = parseDockCommandPayload(encoded);
        CHECK(parsed.primaryValue == L"Left");
        CHECK(parsed.targetDisplayId == L"\\\\.\\DISPLAY2");

        const auto legacy = parseDockCommandPayload(L"Right");
        CHECK(legacy.primaryValue == L"Right");
        CHECK(legacy.targetDisplayId.empty());

        const auto displayOnly = parseDockCommandPayload(encodeDockCommandPayload(L"", L"\\\\.\\DISPLAY3"));
        CHECK(displayOnly.primaryValue.empty());
        CHECK(displayOnly.targetDisplayId == L"\\\\.\\DISPLAY3");
    }

    // 4. 缺陷 #11：主屏 FullscreenGuard 冷启动/拓扑刷新可选 Z 序基线扫描
    {
        using namespace island::fullscreen;
        FullscreenGuard guard;
        const MonitorId primaryMonId = 1001;
        const MonitorId secondaryMonId = 2002;
        const Rect primaryBounds{0, 0, 1920, 1080};

        // 冷启动时前台焦点在副屏普通窗口上，主屏上已有无边框全屏游戏
        WindowSnapshot fgSecondary{};
        fgSecondary.handle = 0x5001;
        fgSecondary.exists = true;
        fgSecondary.visible = true;
        fgSecondary.monitor = secondaryMonId;
        fgSecondary.bounds = Rect{2000, 120, 2800, 700};

        WindowSnapshot bgBorderlessFs{};
        bgBorderlessFs.handle = 0x5002;
        bgBorderlessFs.exists = true;
        bgBorderlessFs.visible = true;
        bgBorderlessFs.monitor = primaryMonId;
        bgBorderlessFs.bounds = primaryBounds;

        EvaluationInput evalIn{};
        evalIn.enabled = true;
        evalIn.islandMonitor = primaryMonId;
        evalIn.islandMonitorBounds = primaryBounds;
        evalIn.foreground = fgSecondary;

        const std::vector<WindowSnapshot> zOrder{fgSecondary, bgBorderlessFs};

        // 常态帧不带基线扫描：保持 O(1) 零全枚举，返回 Inactive
        const auto noBaseline = evaluateWithOptionalBaseline(guard, evalIn, false, zOrder);
        CHECK(!noBaseline.active);
        CHECK(noBaseline.reason == TransitionReason::Inactive);

        // 冷启动/拓扑刷新开启基线扫描：立即识别主屏无边框全屏并建立记忆
        const auto withBaseline = evaluateWithOptionalBaseline(guard, evalIn, true, zOrder);
        CHECK(withBaseline.active);
        CHECK(withBaseline.triggerWindow == 0x5002);
        CHECK(withBaseline.reason == TransitionReason::EnteredFromZOrderBaseline);

        // 关闭后在任务栏/控制中心获得焦点时重开，不得用基线扫描复活旧全屏目标。
        guard.reset();
        for (const auto role : {WindowRole::SystemTransient, WindowRole::ControlCenter,
                                WindowRole::DotIsleSelf, WindowRole::DesktopShell}) {
            auto transientInput = evalIn;
            transientInput.foreground = fgSecondary;
            transientInput.foreground.monitor = primaryMonId;
            transientInput.foreground.role = role;
            const auto transient = evaluateWithOptionalBaseline(guard, transientInput, true, zOrder);
            CHECK(!transient.active);
            CHECK(guard.triggerWindow() == 0);
            guard.reset();
        }
        const auto reseeded = evaluateWithOptionalBaseline(guard, evalIn, true, zOrder);
        CHECK(reseeded.active);

        // Scenario 8 回归：关闭 HideIslandWhenFullscreen 清空记忆 -> 前台切到 Shell_TrayWnd
        // 临时焦点且背后仍有全屏窗 -> 重新开启 HideIslandWhenFullscreen（allowBaselineScan=false）
        // 不得复活旧全屏压制；仅当全屏窗重新成为前台时通过 O(1) 路径立即命中。
        {
            FullscreenGuard toggleGuard;
            EvaluationInput fsFgInput{};
            fsFgInput.enabled = true;
            fsFgInput.islandMonitor = primaryMonId;
            fsFgInput.islandMonitorBounds = primaryBounds;
            fsFgInput.foreground = bgBorderlessFs;
            const auto initialFs = evaluateWithOptionalBaseline(toggleGuard, fsFgInput, false, zOrder);
            CHECK(initialFs.active);
            CHECK(toggleGuard.triggerWindow() == 0x5002);

            // 关闭 HideIslandWhenFullscreen 清空记忆
            toggleGuard.reset();
            EvaluationInput disabledInput = fsFgInput;
            disabledInput.enabled = false;
            const auto disabledRes = evaluateWithOptionalBaseline(toggleGuard, disabledInput, false, zOrder);
            CHECK(!disabledRes.active);
            CHECK(disabledRes.fullscreenDetected);
            CHECK(toggleGuard.triggerWindow() == 0);

            // 前台切换到 Shell_TrayWnd 临时焦点，背后全屏窗仍在 Z 序中
            WindowSnapshot trayFg{};
            trayFg.handle = 0x5099;
            trayFg.exists = true;
            trayFg.visible = true;
            trayFg.monitor = primaryMonId;
            trayFg.role = WindowRole::SystemTransient;
            trayFg.bounds = Rect{0, 1040, 1920, 1080};

            EvaluationInput reenableTrayInput{};
            reenableTrayInput.enabled = true;
            reenableTrayInput.islandMonitor = primaryMonId;
            reenableTrayInput.islandMonitorBounds = primaryBounds;
            reenableTrayInput.foreground = trayFg;
            const std::vector<WindowSnapshot> trayZOrder{trayFg, bgBorderlessFs};

            const auto reenabledUnderTray = evaluateWithOptionalBaseline(
                toggleGuard, reenableTrayInput, false, trayZOrder);
            CHECK(!reenabledUnderTray.active);
            CHECK(toggleGuard.triggerWindow() == 0);

            // 当全屏窗本身切回前台时，无需基线扫描即可通过 O(1) 路径立即恢复压制
            const auto foregroundAgain = evaluateWithOptionalBaseline(
                toggleGuard, fsFgInput, false, trayZOrder);
            CHECK(foregroundAgain.active);
            CHECK(toggleGuard.triggerWindow() == 0x5002);
        }

        // 全屏窗口关闭后自动退出抑制
        WindowSnapshot closedFs = bgBorderlessFs;
        closedFs.exists = false;
        closedFs.visible = false;
        evalIn.remembered = closedFs;
        const auto afterExit = evaluateWithOptionalBaseline(guard, evalIn, false, zOrder);
        CHECK(!afterExit.active);
        CHECK(afterExit.reason == TransitionReason::ExitedTargetInvalid);
    }
}

void testPausedPrimaryFullscreenHookPoolRetention() {
    using namespace island::mm_runtime;
    // Issue #9: 主屏全屏暂停且焦点切到副屏普通窗时，合并后的目标列表必须仍保留主屏全屏触发窗，
    // 确保 planFullscreenHookPoolDiff 不会把主屏全屏窗的作用域钩子卸载。
    const std::uint64_t primaryFsHwnd = 0x1001;
    const std::uint64_t secondaryFgHwnd = 0x2002;
    const std::vector<std::uint64_t> secTriggers = {secondaryFgHwnd};
    const auto merged = mergeFullscreenHookTargets(primaryFsHwnd, secTriggers);
    CHECK(merged.size() == 2);
    CHECK(std::find(merged.begin(), merged.end(), primaryFsHwnd) != merged.end());
    CHECK(std::find(merged.begin(), merged.end(), secondaryFgHwnd) != merged.end());

    const std::vector<HookTargetDescriptor> desiredDescriptors = {
        {merged[0], 4100u, 5100u},
        {merged[1], 4200u, 5200u},
    };
    const std::vector<HookTargetKey> currentKeys = {{4100u, 5100u}};
    const auto diff = planFullscreenHookPoolDiff(desiredDescriptors, currentKeys, /*selfPid=*/9999u);
    CHECK(diff.toRemove.empty());
    CHECK(diff.toAdd.size() == 1 && diff.toAdd[0] == (HookTargetKey{4200u, 5200u}));
    CHECK(std::find(diff.watchedHwnds.begin(), diff.watchedHwnds.end(), primaryFsHwnd) != diff.watchedHwnds.end());

    // 去重与忽略 0 句柄
    const std::vector<std::uint64_t> dupTriggers = {0, primaryFsHwnd, secondaryFgHwnd, secondaryFgHwnd};
    const auto deduped = mergeFullscreenHookTargets(primaryFsHwnd, dupTriggers);
    CHECK(deduped.size() == 2);
}

} // namespace

int main() {
    testConstrainedIslandPlacementNoOverflow();
    testNegativeCoordDragSnapAndVerticalTaskbar();
    testAutoHideAndMultiMonitorTaskbarOwnership();
    testWidgetDpiAndHotplugClamping();
    testSecondaryFullscreenZOrderDetection();
    testPerMonitorSuspensionAndRenderPacing();
    testTaskbarFallbackAndTopTaskbarDragSnap();
    testMultiMonitorFullscreenZOrderBaselineAndHookPool();
    testSecondaryDpiAndCrossMonitorSideDockPayload();
    testPausedPrimaryFullscreenHookPoolRetention();

    if (gFailures != 0) {
        std::fprintf(stderr, "multimonitor_runtime_test: %d/%d checks FAILED\n", gFailures, gChecks);
        return 1;
    }
    std::printf("multimonitor_runtime_test: all %d checks passed\n", gChecks);
    return 0;
}
