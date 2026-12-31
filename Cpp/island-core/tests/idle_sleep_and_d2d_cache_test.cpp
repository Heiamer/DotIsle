#include "host_idle_scheduler.h"
#include "desktop_widget_scheduler.h"
#include "desktop_render_cache.h"
#include "expanded_card_dispatch_core.h"
#include "../include/music.h"
#include "frame_pacing_core.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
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

void testHostIdleScheduler() {
    using namespace island::host_idle;

    // 1. 空闲稳态：所有定时源均关闭 -> 不武装 WaitableTimer，MsgWait 超时为 INFINITE
    {
        LoopWaitInput in{};
        in.nowNs = 1'000'000'000LL;
        const auto plan = computeLoopWaitPlan(in);
        check(!plan.armWaitableTimer && plan.timerDelayNs == 0 && plan.msgWaitTimeoutMs == kInfiniteWaitMs,
              "host_idle: steady idle enters INFINITE sleep with no timer");
    }

    // 2. 动画节拍：精确等待下一帧（8.333ms / 120Hz）
    {
        LoopWaitInput in{};
        in.nowNs = 5'000'000'000LL;
        in.animationPaced = true;
        in.animationNextNs = in.nowNs + 8'333'333LL;
        const auto plan = computeLoopWaitPlan(in);
        check(plan.armWaitableTimer && plan.timerDelayNs == 8'333'333LL && plan.msgWaitTimeoutMs == kInfiniteWaitMs,
              "host_idle: animation pacing arms exact 120Hz waitable timer");
    }

    // 3. 多到期源竞争：精确选取最早的到期时间（渲染重试 100ms < 悬停 220ms < 托盘恢复 250ms < 暂停隐藏 3000ms）
    {
        LoopWaitInput in{};
        in.nowNs = 10'000'000'000LL;
        in.hasRenderRetry = true;
        in.renderRetryNs = in.nowNs + 100'000'000LL;
        in.hoverEntering = true;
        in.hoverEnterDeadlineNs = in.nowNs + 220'000'000LL;
        in.trayRecoveryPending = true;
        in.trayRecoveryRemainingNs = 250'000'000LL;
        in.quietHidePending = true;
        in.quietHideDeadlineNs = in.nowNs + 3'000'000'000LL;
        const auto plan = computeLoopWaitPlan(in);
        check(plan.armWaitableTimer && plan.timerDelayNs == 100'000'000LL,
              "host_idle: earliest deadline wins across concurrent timers");
    }

    // 4. 过期到期时间钳制到 100ns（防负值或 0 忙等）
    {
        LoopWaitInput in{};
        in.nowNs = 20'000'000'000LL;
        in.hoverLeaving = true;
        in.hoverLeaveDeadlineNs = in.nowNs - 50'000'000LL;
        const auto plan = computeLoopWaitPlan(in);
        check(plan.armWaitableTimer && plan.timerDelayNs == 100LL,
              "host_idle: overdue deadline clamps to minimum 100ns tick");
    }

    // 5. 外部文件拖拽期间启用 ~30Hz 热区检测，结束后立刻恢复 INFINITE
    {
        LoopWaitInput dragging{};
        dragging.nowNs = 30'000'000'000LL;
        dragging.activeExternalDrag = true;
        const auto pDrag = computeLoopWaitPlan(dragging);
        dragging.activeExternalDrag = false;
        const auto pAfter = computeLoopWaitPlan(dragging);
        check(pDrag.armWaitableTimer && pDrag.timerDelayNs == kActiveDragPollIntervalNs &&
              !pAfter.armWaitableTimer && pAfter.msgWaitTimeoutMs == kInfiniteWaitMs,
              "host_idle: external file drag polls only while active then returns to INFINITE");
    }

    // 6. 作用域全屏 WinEvent 过滤：屏蔽无关窗口与子控件
    {
        constexpr std::uint64_t fg = 0x1001;
        constexpr std::uint64_t trig = 0x2002;
        constexpr std::uint64_t other = 0x9999;
        check(shouldAcceptScopedFullscreenEvent(fg, 0, 0, fg, trig),
              "host_idle: scoped fullscreen filter accepts foreground OBJID_WINDOW");
        check(shouldAcceptScopedFullscreenEvent(trig, 0, 0, fg, trig),
              "host_idle: scoped fullscreen filter accepts remembered trigger OBJID_WINDOW");
        check(!shouldAcceptScopedFullscreenEvent(other, 0, 0, fg, trig),
              "host_idle: scoped fullscreen filter rejects unrelated HWND");
        check(!shouldAcceptScopedFullscreenEvent(fg, -4, 0, fg, trig) &&
              !shouldAcceptScopedFullscreenEvent(fg, 0, 1, fg, trig),
              "host_idle: scoped fullscreen filter rejects non-window/child objects");
    }

    // 7. 拖拽进程钩子门控：关闭暂存架/锁屏/自身进程/PID 0 均拒绝挂载
    {
        check(shouldMonitorDragProcess(true, false, 4321, 1000),
              "host_idle: drag process hook allowed for external process when shelf enabled");
        check(!shouldMonitorDragProcess(false, false, 4321, 1000) &&
              !shouldMonitorDragProcess(true, true, 4321, 1000) &&
              !shouldMonitorDragProcess(true, false, 1000, 1000) &&
              !shouldMonitorDragProcess(true, false, 0, 1000),
              "host_idle: drag process hook blocked when disabled, locked, self, or pid=0");
    }

    // 8. 底部 OSD 自动隐藏 (1600ms) 与隐藏后资源回收 (30s) 均能唤醒睡眠
    {
        LoopWaitInput hideIn{};
        hideIn.nowNs = 40'000'000'000LL;
        hideIn.bottomHidePending = true;
        hideIn.bottomHideDeadlineNs = hideIn.nowNs + 1'605'000'000LL;
        const auto pHide = computeLoopWaitPlan(hideIn);
        check(pHide.armWaitableTimer && pHide.timerDelayNs == 1'605'000'000LL,
              "host_idle: bottom OSD auto-hide wakes before INFINITE sleep");

        LoopWaitInput cleanupIn{};
        cleanupIn.nowNs = 42'000'000'000LL;
        cleanupIn.bottomCleanupPending = true;
        cleanupIn.bottomCleanupDeadlineNs = cleanupIn.nowNs + 30'000'000'000LL;
        const auto pCleanup = computeLoopWaitPlan(cleanupIn);
        check(pCleanup.armWaitableTimer && pCleanup.timerDelayNs == 30'000'000'000LL,
              "host_idle: bottom OSD 30s renderer cleanup wakes before INFINITE sleep");
    }

    // 9. 主屏空闲 + 副屏处于退避：必须按副屏最早退避截止时间武装 WaitableTimer，恢复后回到 INFINITE
    {
        LoopWaitInput secBackoff{};
        secBackoff.nowNs = 50'000'000'000LL;
        secBackoff.animationPaced = false;
        secBackoff.hasRenderRetry = true;
        secBackoff.renderRetryNs = secBackoff.nowNs + 100'000'000LL; // 副屏 100ms 退避
        const auto pBackoff = computeLoopWaitPlan(secBackoff);
        secBackoff.hasRenderRetry = false;
        const auto pRecovered = computeLoopWaitPlan(secBackoff);
        check(pBackoff.armWaitableTimer && pBackoff.timerDelayNs == 100'000'000LL &&
                  pBackoff.msgWaitTimeoutMs == kInfiniteWaitMs &&
                  !pRecovered.armWaitableTimer && pRecovered.msgWaitTimeoutMs == kInfiniteWaitMs,
              "host_idle: secondary monitor backoff wakes idle main loop then returns to INFINITE after recovery");
    }

    // 10. BottomHint 暂停计时器调度：杜绝悬停/键盘焦点超 1600ms 后的 100ns 忙等自旋
    {
        constexpr std::int64_t kNowNs = 100'000'000'000LL;

        // 10a. 悬停超过 1700ms（wall-clock 已超过 1600ms，但倒计时已暂停）：应以 160ms 有界轮询，绝非 100ns 自旋
        {
            BottomHintWaitInput bh{};
            bh.nowNs = kNowNs;
            bh.visible = true;
            bh.policyActive = true;
            bh.pausedByHover = true;
            bh.pausedByFocus = false;
            bh.remainingMs = 1600;
            const auto sched = computeBottomHintWaitSchedule(bh);
            LoopWaitInput loopIn{};
            loopIn.nowNs = kNowNs;
            loopIn.bottomHidePending = sched.pending;
            loopIn.bottomHideDeadlineNs = sched.deadlineNs;
            const auto plan = computeLoopWaitPlan(loopIn);
            check(sched.pending &&
                      sched.deadlineNs == kNowNs + kBottomHintHoverPollIntervalNs &&
                      plan.armWaitableTimer &&
                      plan.timerDelayNs == kBottomHintHoverPollIntervalNs &&
                      plan.timerDelayNs > 100'000'000LL,
                  "host_idle: hovered BottomHint past 1600ms uses bounded 160ms poll instead of 100ns busy spin");
        }

        // 10b. 移出悬停后（wall-clock 已 2200ms，真实剩余 600ms）：按 remainingMs + 5ms 安全余量精确唤醒
        {
            BottomHintWaitInput bh{};
            bh.nowNs = kNowNs;
            bh.visible = true;
            bh.policyActive = true;
            bh.pausedByHover = false;
            bh.pausedByFocus = false;
            bh.remainingMs = 600;
            const auto sched = computeBottomHintWaitSchedule(bh);
            LoopWaitInput loopIn{};
            loopIn.nowNs = kNowNs;
            loopIn.bottomHidePending = sched.pending;
            loopIn.bottomHideDeadlineNs = sched.deadlineNs;
            const auto plan = computeLoopWaitPlan(loopIn);
            check(sched.pending &&
                      plan.armWaitableTimer &&
                      plan.timerDelayNs == 600LL * 1'000'000LL + kBottomHintDeadlineMarginNs,
                  "host_idle: unhovered BottomHint schedules exact remainingMs + 5ms margin");
        }

        // 10c. 键盘焦点持有期间（2000ms+）：零轮询，直接进入 INFINITE 睡眠
        {
            BottomHintWaitInput bh{};
            bh.nowNs = kNowNs;
            bh.visible = true;
            bh.policyActive = true;
            bh.pausedByHover = false;
            bh.pausedByFocus = true;
            bh.remainingMs = 1600;
            const auto sched = computeBottomHintWaitSchedule(bh);
            LoopWaitInput loopIn{};
            loopIn.nowNs = kNowNs;
            loopIn.bottomHidePending = sched.pending;
            loopIn.bottomHideDeadlineNs = sched.deadlineNs;
            const auto plan = computeLoopWaitPlan(loopIn);
            check(!sched.pending && !plan.armWaitableTimer && plan.msgWaitTimeoutMs == kInfiniteWaitMs,
                  "host_idle: focused BottomHint enters INFINITE sleep with zero polling");
        }

        // 10d. 未暂停但剩余时间为 0ms：仍给予 5ms 安全余量，绝不退化为 100ns 忙等
        {
            BottomHintWaitInput bh{};
            bh.nowNs = kNowNs;
            bh.visible = true;
            bh.policyActive = true;
            bh.pausedByHover = false;
            bh.pausedByFocus = false;
            bh.remainingMs = 0;
            const auto sched = computeBottomHintWaitSchedule(bh);
            check(sched.pending &&
                      sched.deadlineNs == kNowNs + kBottomHintDeadlineMarginNs,
                  "host_idle: zero remaining dismiss time uses 5ms safety margin");
        }

        // 10e. 不可见状态：不武装任何定时器
        {
            BottomHintWaitInput bh{};
            bh.nowNs = kNowNs;
            bh.visible = false;
            bh.policyActive = true;
            bh.pausedByHover = true;
            bh.remainingMs = 1000;
            const auto sched = computeBottomHintWaitSchedule(bh);
            check(!sched.pending,
                  "host_idle: hidden BottomHint never arms timer");
        }
    }
}

void testDesktopWidgetScheduler() {
    using namespace island::desktop_widget;

    // 1. 组件时间粒度分类准确性
    {
        check(classifyWidgetTimeGranularity(L"analogClock", L"small") == TimeGranularity::Second &&
              classifyWidgetTimeGranularity(L"clock", L"small") == TimeGranularity::Second &&
              classifyWidgetTimeGranularity(L"clock", L"medium") == TimeGranularity::Second &&
              classifyWidgetTimeGranularity(L"clock", L"large") == TimeGranularity::Second,
              "desktop_scheduler: second-granularity widgets classified accurately");
        check(classifyWidgetTimeGranularity(L"glassClock", L"medium") == TimeGranularity::Minute &&
              classifyWidgetTimeGranularity(L"worldClock", L"medium") == TimeGranularity::Minute &&
              classifyWidgetTimeGranularity(L"today", L"medium") == TimeGranularity::Minute &&
              classifyWidgetTimeGranularity(L"daylight", L"medium") == TimeGranularity::Minute &&
              classifyWidgetTimeGranularity(L"schedule", L"medium") == TimeGranularity::Minute &&
              classifyWidgetTimeGranularity(L"uptime", L"medium") == TimeGranularity::Minute &&
              classifyWidgetTimeGranularity(L"photoFrame", L"small") == TimeGranularity::Minute &&
              classifyWidgetTimeGranularity(L"storage", L"medium") == TimeGranularity::Minute,
              "desktop_scheduler: minute-granularity widgets classified accurately");
        check(classifyWidgetTimeGranularity(L"calendar", L"small") == TimeGranularity::Day &&
              classifyWidgetTimeGranularity(L"miniCalendar", L"medium") == TimeGranularity::Day &&
              classifyWidgetTimeGranularity(L"yearProgress", L"medium") == TimeGranularity::Day &&
              classifyWidgetTimeGranularity(L"anniversary", L"medium") == TimeGranularity::Day &&
              classifyWidgetTimeGranularity(L"countdown", L"medium") == TimeGranularity::Day &&
              classifyWidgetTimeGranularity(L"quote", L"medium") == TimeGranularity::Day,
              "desktop_scheduler: day-granularity widgets classified accurately");
        check(classifyWidgetTimeGranularity(L"note", L"medium") == TimeGranularity::None &&
              classifyWidgetTimeGranularity(L"weather", L"medium") == TimeGranularity::None &&
              classifyWidgetTimeGranularity(L"systemPro", L"medium") == TimeGranularity::None &&
              classifyWidgetTimeGranularity(L"aiQuota", L"medium") == TimeGranularity::None &&
              classifyWidgetTimeGranularity(L"clipboard", L"medium") == TimeGranularity::None &&
              classifyWidgetTimeGranularity(L"focus", L"small") == TimeGranularity::None,
              "desktop_scheduler: event-driven static/snapshot widgets classified as None");
    }

    // 2. 无组件或全静态组件 -> INFINITE 睡眠（零 500ms/1s/15s 轮询）
    {
        LocalClockTime now{2026, 12, 24, 14, 30, 22, 450, 900'000};
        std::vector<WidgetScheduleEntry> empty;
        check(computeDesktopWaitTimeoutMs(empty, now) == kInfiniteWaitMs,
              "desktop_scheduler: empty widget list sleeps INFINITE");

        std::array<WidgetScheduleEntry, 3> staticOnly{{
            {TimeGranularity::None, false, false, 0},
            {TimeGranularity::None, false, false, 0},
            {TimeGranularity::None, false, false, 0},
        }};
        check(computeDesktopWaitTimeoutMs(staticOnly, now) == kInfiniteWaitMs,
              "desktop_scheduler: static-only widgets sleep INFINITE");
    }

    // 3. 动态时钟组件精确边界唤醒（秒 / 分 / uptime / 日 / 翻页动画）
    {
        LocalClockTime now{2026, 12, 24, 12, 34, 56, 250, 125'000};
        check(msUntilNextTimeBoundary(TimeGranularity::Second, now) == 750u,
              "desktop_scheduler: second boundary computes exact 750ms");
        check(msUntilNextTimeBoundary(TimeGranularity::Minute, now) == 3'750u,
              "desktop_scheduler: minute boundary computes exact 3750ms");
        check(msUntilNextTimeBoundary(TimeGranularity::Minute, now, true) == 55'000u,
              "desktop_scheduler: uptime minute boundary computes exact 55000ms");

        LocalClockTime nearMidnight{2026, 12, 24, 23, 59, 50, 500, 100'000};
        check(msUntilNextTimeBoundary(TimeGranularity::Day, nearMidnight) == 9'500u,
              "desktop_scheduler: day boundary computes exact 9500ms to midnight");

        std::array<WidgetScheduleEntry, 2> mixed{{
            {TimeGranularity::Minute, false, false, 0},
            {TimeGranularity::None, false, true, 12u},
        }};
        check(computeDesktopWaitTimeoutMs(mixed, now) == 12u,
              "desktop_scheduler: active flip animation clamps wait to remaining 12ms");

        mixed[1].clockFlipAnimating = false;
        check(computeDesktopWaitTimeoutMs(mixed, now) == 3'750u,
              "desktop_scheduler: after flip completes, falls back to exact minute boundary");
    }

    // 4. 数据不变零重绘与内容指纹敏感性
    {
        LocalClockTime t1{2026, 12, 24, 10, 20, 5, 100, 60'000};
        LocalClockTime t2{2026, 12, 24, 10, 20, 45, 900, 100'000}; // 同一分钟
        LocalClockTime t3{2026, 12, 24, 10, 21, 0, 10, 120'000};   // 跨分钟

        auto buildHash = [](std::wstring_view note, const LocalClockTime& t, TimeGranularity g) {
            ContentHasher h;
            h.mixString(L"w-1");
            h.mixString(note);
            h.mixU64(computeTimeBucket(g, t));
            return h.finish();
        };

        const auto h1 = buildHash(L"hello", t1, TimeGranularity::Minute);
        const auto h2 = buildHash(L"hello", t2, TimeGranularity::Minute);
        const auto h3 = buildHash(L"hello", t3, TimeGranularity::Minute);
        const auto h4 = buildHash(L"hello!", t1, TimeGranularity::Minute);

        check(h1 == h2 && !shouldRepaintWidget(false, true, false, h2, h1),
              "desktop_scheduler: unchanged data within same minute bucket triggers zero repaints");
        check(h1 != h3 && shouldRepaintWidget(false, true, false, h3, h1),
              "desktop_scheduler: minute rollover changes bucket and triggers repaint");
        check(h1 != h4 && shouldRepaintWidget(false, true, false, h4, h1),
              "desktop_scheduler: content change changes hash and triggers repaint");
        check(shouldRepaintWidget(false, false, false, h1, h1),
              "desktop_scheduler: first paint always executes even if hashes match");
    }

    // 5. 缺陷 #9：非玻璃但含秒级/翻页动画组件同样参与遮挡休眠探测，纯静态无玻璃组件则跳过扫描
    {
        check(!shouldCheckOcclusion(true, true, false, false, false, false),
              "desktop_scheduler: non-glass static-only widgets skip occlusion polling");
        check(shouldCheckOcclusion(true, true, false, false, false, true),
              "desktop_scheduler: non-glass timed/animated widgets enable occlusion check");
        check(!shouldCheckOcclusion(true, true, false, false, true, true),
              "desktop_scheduler: sessionSuspended skips occlusion check even for timed widgets");
        check(shouldCheckOcclusion(true, true, true, false, false, false),
              "desktop_scheduler: glass widgets still enable occlusion check");
    }
}

void testExpandedCardDispatchAndPrimaryFramePacing() {
    // 缺陷 #5：任务栏 / 侧边栏展开态待办与文件中转站卡片交互分发
    {
        using namespace island::expanded_dispatch;
        const auto completeAct = resolveTodoSurfaceAction(true, 5, 2, 404.f, 80.f, 64.f);
        check(completeAct.kind == TodoSurfaceActionKind::Complete && completeAct.itemIndex == 2,
              "expanded_dispatch: todo left-side click dispatches Complete with scroll offset");
        const auto snoozeAct = resolveTodoSurfaceAction(true, 5, 2, 404.f, 350.f, 98.f);
        check(snoozeAct.kind == TodoSurfaceActionKind::Snooze && snoozeAct.itemIndex == 3,
              "expanded_dispatch: todo right-side click dispatches Snooze with scroll offset");
        const auto missAct = resolveTodoSurfaceAction(true, 5, 0, 404.f, 80.f, 20.f);
        check(missAct.kind == TodoSurfaceActionKind::None,
              "expanded_dispatch: click outside todo rows returns None");

        const auto clearHit = hitTestShelfCard(true, 3, 404.f, 0.f, 310.f, 24.f);
        check(clearHit.kind == ShelfHitKind::ClearButton,
              "expanded_dispatch: shelf clear button hit-tests accurately");
        ShelfPressState clearPress{};
        clearPress.pressedClear = true;
        const auto clearRel = resolveShelfReleaseAction(clearPress, clearHit, 3);
        check(clearRel.kind == ShelfReleaseActionKind::ClearAll && clearRel.consumed,
              "expanded_dispatch: shelf clear release dispatches ClearAll and consumes event");

        const auto card0 = ShelfGridGeometry::cardBox(0, 0.f);
        const auto delBox0 = ShelfGridGeometry::deleteHitBox(card0);
        const auto delHit = hitTestShelfCard(true, 3, 404.f, 0.f, delBox0.left + 8.f, delBox0.top + 8.f);
        check(delHit.kind == ShelfHitKind::DeleteButton && delHit.itemIndex == 0,
              "expanded_dispatch: shelf item delete button hit-tests accurately");
        ShelfPressState delPress{};
        delPress.pressedDeleteIndex = 0;
        const auto delRel = resolveShelfReleaseAction(delPress, delHit, 3);
        check(delRel.kind == ShelfReleaseActionKind::RemoveItem && delRel.itemIndex == 0 && delRel.consumed,
              "expanded_dispatch: shelf delete release dispatches RemoveItem(0) and consumes event");

        const auto itemHit = hitTestShelfCard(true, 3, 404.f, 0.f, card0.left + 20.f, card0.top + 40.f);
        check(itemHit.kind == ShelfHitKind::ItemCard && itemHit.itemIndex == 0,
              "expanded_dispatch: shelf item card hit-tests accurately");
        ShelfPressState itemPress{};
        itemPress.pressedItemIndex = 0;
        const auto itemRel = resolveShelfReleaseAction(itemPress, itemHit, 3);
        check(itemRel.kind == ShelfReleaseActionKind::OpenItem && itemRel.itemIndex == 0 && itemRel.consumed,
              "expanded_dispatch: shelf item release consumes event instead of collapsing card");
    }

    // 展开态输入必须与实际渲染坐标一致，覆盖行边界、删除热区与清空按钮外侧。
    {
        using namespace island::expanded_dispatch;
        const auto second = resolveTodoSurfaceAction(true, 3, 0, 404.f, 50.f, 85.f);
        check(second.kind == TodoSurfaceActionKind::Complete && second.itemIndex == 1,
              "expanded_dispatch: rendered second todo row operates on second item");
        check(hitTestTodoRowIndex(true, 3, 404.f, 20.f, 50.f) == 0,
              "expanded_dispatch: top edge of rendered first todo row remains clickable");
        check(hitTestTodoRowIndex(true, 1, 404.f, 50.f, 100.f) == -1,
              "expanded_dispatch: empty todo rows have no hover target");
        const auto item = hitTestShelfCard(true, 3, 404.f, 0.f, 50.f, 50.f);
        check(item.kind == ShelfHitKind::ItemCard && item.itemIndex == 0,
              "expanded_dispatch: top edge of rendered shelf item remains clickable");
        const auto delBox = island::ActivityLayout::ShelfGrid::deleteHitBox(
            island::ActivityLayout::ShelfGrid::cardBox(0, 0.f));
        const auto del = hitTestShelfCard(true, 3, 404.f, 0.f,
            delBox.left + delBox.width / 2.f, delBox.top + delBox.height / 2.f);
        check(del.kind == ShelfHitKind::DeleteButton && del.itemIndex == 0,
              "expanded_dispatch: rendered shelf delete button matches its hit target");
        check(hitTestShelfCard(true, 3, 404.f, 0.f, 290.f, 28.f).kind == ShelfHitKind::None,
              "expanded_dispatch: clicking outside rendered clear button never clears all files");
    }

    // 缺陷 #10：顶部 5px 隐藏微条与 14px 迷你胶囊收起态帧率门控（严禁后台 30FPS 空转）
    {
        using namespace island::frame_pacing;
        PrimaryFramePacingInput base{};
        base.presented = true;
        base.isMusicCard = true;
        base.framePlaying = true;
        base.cardAnimation = true;
        base.effectiveAnim = true;
        base.musicGlow = true;
        base.updateGlow = true;
        base.glowFading = true;
        base.lyricParticlesActive = true;
        base.karaokeActive = true;
        base.musicDualCard = true;
        base.lyricScroll60Eligible = true;
        base.frameAgeSec = 10.f;

        PrimaryFramePacingInput hiddenIn = base;
        hiddenIn.hiddenStrip = true;
        hiddenIn.frameHeight = 5.f;
        const auto hiddenOut = evaluatePrimaryFramePacing(hiddenIn);
        check(!hiddenOut.animate && !hiddenOut.glowAnim && !hiddenOut.waveAnim && !hiddenOut.updateGlowAnim && !hiddenOut.lyricScroll60,
              "frame_pacing: hiddenStrip suppresses invisible glow/wave/karaoke/lyric animations (zero 30FPS spin)");

        PrimaryFramePacingInput miniIn = base;
        miniIn.cardMini = true;
        miniIn.tier = 0;
        miniIn.frameHeight = 14.f;
        miniIn.updateGlow = false;
        const auto miniOut = evaluatePrimaryFramePacing(miniIn);
        check(!miniOut.animate && !miniOut.glowAnim && !miniOut.waveAnim && !miniOut.lyricScroll60,
              "frame_pacing: mini collapsed capsule (tier=0) suppresses invisible glow/wave animations");

        PrimaryFramePacingInput miniExpandedIn = miniIn;
        miniExpandedIn.tier = 2;
        miniExpandedIn.frameHeight = 192.f;
        const auto miniExpandedOut = evaluatePrimaryFramePacing(miniExpandedIn);
        check(miniExpandedOut.animate && miniExpandedOut.glowAnim && miniExpandedOut.lyricScroll60,
              "frame_pacing: mini expanded card (tier=2) keeps glow and lyric scroll active");

        const auto normalOut = evaluatePrimaryFramePacing(base);
        check(normalOut.animate && normalOut.glowAnim && normalOut.waveAnim && normalOut.intervalNs == kInterval120HzNs,
              "frame_pacing: normal playing music card preserves 120Hz fastAnim pacing");
    }
}

void testDesktopRenderCache() {
    using namespace island::desktop_cache;

    // 1. 同尺寸/DPI/超采样复用，避免重复创建 D2D/WIC 资源
    {
        CacheStats stats{};
        const auto k1 = makeSurfaceCacheKey(164, 164, 1.25f, 2, 0);
        SurfaceCacheKey cached{};
        bool hasLive = false;

        auto a0 = evaluateSurfaceCache(cached, k1, hasLive, false);
        stats.record(a0);
        check(a0 == CacheAction::Rebuild, "d2d_cache: initial render triggers Rebuild");

        cached = k1;
        hasLive = true;
        for (int i = 0; i < 20; ++i) {
            auto a = evaluateSurfaceCache(cached, k1, hasLive, false);
            stats.record(a);
        }
        check(stats.hits == 20 && stats.rebuilds == 1,
              "d2d_cache: 20 steady renders reuse cached surface with zero rebuilds");
    }

    // 2. 尺寸变化 / DPI 变化 / 超采样因子变化 / 设备丢失均安全重建
    {
        const auto base = makeSurfaceCacheKey(164, 164, 1.25f, 2, 0);
        const auto resized = makeSurfaceCacheKey(340, 164, 1.25f, 2, 0);
        const auto dpiChanged = makeSurfaceCacheKey(164, 164, 1.50f, 2, 0);
        const auto factorChanged = makeSurfaceCacheKey(164, 164, 1.25f, 1, 0);
        const auto epochChanged = makeSurfaceCacheKey(164, 164, 1.25f, 2, 1);

        check(evaluateSurfaceCache(base, resized, true, false) == CacheAction::Rebuild,
              "d2d_cache: widget resize triggers Rebuild");
        check(evaluateSurfaceCache(base, dpiChanged, true, false) == CacheAction::Rebuild,
              "d2d_cache: DPI scale change triggers Rebuild");
        check(evaluateSurfaceCache(base, factorChanged, true, false) == CacheAction::Rebuild,
              "d2d_cache: oversample factor change triggers Rebuild");
        check(evaluateSurfaceCache(base, epochChanged, true, false) == CacheAction::Rebuild,
              "d2d_cache: deviceEpoch bump triggers Rebuild");
        check(evaluateSurfaceCache(base, base, true, true) == CacheAction::Rebuild,
              "d2d_cache: deviceLost flag forces Rebuild");
    }

    // 3. GDI 分层表面缓存命中与尺寸变更重建
    {
        check(evaluateGdiSurfaceCache(205, 205, 205, 205, true) == CacheAction::Reuse,
              "d2d_cache: GDI surface reuses matching pixel dimensions");
        check(evaluateGdiSurfaceCache(205, 205, 425, 205, true) == CacheAction::Rebuild,
              "d2d_cache: GDI surface rebuilds on pixel resize");
        check(evaluateGdiSurfaceCache(205, 205, 205, 205, false) == CacheAction::Rebuild,
              "d2d_cache: GDI surface rebuilds when handles missing");
    }

    // 4. TextFormat 缓存键区分度与复用命中
    {
        std::unordered_map<TextFormatCacheKey, int, TextFormatCacheKeyHash> map;
        const auto f1 = makeTextFormatKey(16.f, 600, 0, false, false, false);
        const auto f2 = makeTextFormatKey(16.f, 600, 0, false, false, false);
        const auto f3 = makeTextFormatKey(16.f, 600, 0, false, true, false);  // numericHero
        const auto f4 = makeTextFormatKey(16.f, 400, 2, false, false, true);  // clockFont
        const auto f5 = makeTextFormatKey(16.f, 600, 0, true, false, false);  // wrap

        map[f1] = 1;
        map[f3] = 2;
        map[f4] = 3;
        map[f5] = 4;

        check(map.size() == 4 && map.at(f2) == 1 && map.at(f3) == 2 && map.at(f4) == 3 && map.at(f5) == 4,
              "d2d_cache: TextFormat cache key reuses identical specs and separates distinct specs");
    }
}

} // namespace

int main() {
    testHostIdleScheduler();
    testDesktopWidgetScheduler();
    testExpandedCardDispatchAndPrimaryFramePacing();
    testDesktopRenderCache();
    std::printf("\nSummary: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
