#include "desktop_widget_scheduler.h"
#include "desktop_widget_stack_peek_core.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

using namespace island::desktop_widget;

void testQuickPeekLifecycle() {
    QuickPeekState peek;
    CHECK(!peek.isActive());
    CHECK(!peek.wantsTopmost());
    CHECK(!peek.bypassOcclusionSleep());
    CHECK(peek.backdropAlpha() == 0.0f);

    // 外部脉冲 1：进入顶层速览
    CHECK(peek.applyExternalPulse(1, 1000));
    CHECK(peek.isActive());
    CHECK(peek.wantsTopmost());
    CHECK(peek.bypassOcclusionSleep());
    CHECK(peek.backdropAlpha() > 0.2f);

    // 重复相同脉冲不触发翻转
    CHECK(!peek.applyExternalPulse(1, 1050));
    CHECK(peek.isActive());

    // Esc 退出
    CHECK(peek.onEscapeKey(1300));
    CHECK(!peek.isActive());
    CHECK(peek.lastExitReason() == QuickPeekExitReason::EscapeKey);

    // 脉冲 2 再次进入，点击暗背景退出
    CHECK(peek.applyExternalPulse(2, 1600));
    CHECK(peek.isActive());
    CHECK(peek.onBackdropClick(1900));
    CHECK(!peek.isActive());
    CHECK(peek.lastExitReason() == QuickPeekExitReason::BackdropClick);

    // 锁屏/挂起自动退出
    CHECK(peek.enter(2000));
    CHECK(peek.onSessionSuspended(2100));
    CHECK(!peek.isActive());
    CHECK(peek.lastExitReason() == QuickPeekExitReason::SessionSuspended);

    // 120ms 防抖保护
    CHECK(peek.toggle(2500));
    CHECK(peek.isActive());
    CHECK(!peek.toggle(2550));
    CHECK(peek.isActive());
    CHECK(peek.toggle(2700));
    CHECK(!peek.isActive());
}

void testDragDropToStack() {
    std::vector<StackDragCandidate> cands{
        {"w-clock", "small", "", 0, {100, 100, 264, 264}, true, false},
        {"w-music", "medium", "", 0, {300, 100, 640, 264}, true, false},
        {"w-locked", "small", "", 0, {100, 300, 264, 464}, true, true},
    };

    // 同尺寸大幅重叠命中新建叠放
    const auto hit = findStackDropTarget("w-weather", "small", {120, 110, 284, 274}, cands);
    CHECK(hit.has_value());
    CHECK(hit->targetId == "w-clock");
    CHECK(hit->stackId == "stack-w-clock");
    CHECK(hit->creatingNewStack);
    CHECK(hit->targetOrder == 0);
    CHECK(hit->nextOrder == 1);

    // 尺寸不匹配禁止叠放
    const auto mismatch = findStackDropTarget("w-weather", "small", {320, 110, 484, 274}, cands);
    CHECK(!mismatch.has_value());

    // 锁定组件禁止叠放
    const auto lockedHit = findStackDropTarget("w-weather", "small", {105, 305, 269, 469}, cands);
    CHECK(!lockedHit.has_value());

    // 加入已有叠放组时递增 stackOrder
    cands[0].stackId = "stack-main";
    cands[0].stackOrder = 2;
    cands.push_back({"w-hidden-member", "small", "stack-main", 5, {100, 100, 264, 264}, false, false});
    const auto joinHit = findStackDropTarget("w-todo", "small", {110, 110, 274, 274}, cands);
    CHECK(joinHit.has_value());
    CHECK(!joinHit->creatingNewStack);
    CHECK(joinHit->stackId == "stack-main");
    CHECK(joinHit->nextOrder == 6);
}

void testWheelAndStepCycling() {
    const std::vector<std::string> ids{"a", "b", "c"};
    const auto s1 = stepSmartStackActive(ids, "a", 1);
    CHECK(s1.changed && s1.nextActiveId == "b" && s1.nextIndex == 1 && s1.stackSize == 3);

    const auto s2 = stepSmartStackActive(ids, "c", 1);
    CHECK(s2.changed && s2.nextActiveId == "a" && s2.nextIndex == 0);

    const auto s3 = stepSmartStackActive(ids, "a", -1);
    CHECK(s3.changed && s3.nextActiveId == "c" && s3.nextIndex == 2);

    // 高精度触控板微滚累加与防抖
    SmartStackWheelController wheel;
    CHECK(wheel.consumeWheel("s1", -40, 1000) == 0);
    CHECK(wheel.consumeWheel("s1", -40, 1020) == 0);
    CHECK(wheel.consumeWheel("s1", -40, 1040) == 1);
    // 110ms 冷却期内忽略多余滚轮事件
    CHECK(wheel.consumeWheel("s1", -120, 1090) == 0);
    // 冷却过后反向滚动切换上一张
    CHECK(wheel.consumeWheel("s1", 120, 1200) == -1);
}

void testContextAutoRotation() {
    const std::vector<SmartStackAutoCandidate> members{
        {"m-clock", "clock", 0},
        {"m-music", "music", 1},
        {"m-focus", "focus", 2},
        {"m-cal", "schedule", 3},
        {"m-ai", "aiAgentBoard", 4},
    };

    SmartStackContext ctx{};
    CHECK(!selectSmartStackAutoActive(members, ctx, 500'000ULL).has_value());

    // 播放音乐 -> 切到音乐卡
    ctx.musicPlaying = true;
    auto pick = selectSmartStackAutoActive(members, ctx, 500'000ULL);
    CHECK(pick.has_value() && *pick == "m-music");

    // 会议临近优先于音乐
    ctx.meetingSoonMinutes = 8;
    pick = selectSmartStackAutoActive(members, ctx, 500'000ULL);
    CHECK(pick.has_value() && *pick == "m-cal");

    // AI 等待审批优先级最高
    ctx.aiWaitingApproval = true;
    pick = selectSmartStackAutoActive(members, ctx, 500'000ULL);
    CHECK(pick.has_value() && *pick == "m-ai");

    // 用户手动切换后 120s 冷却期内不被自动轮换打断
    CHECK(!selectSmartStackAutoActive(members, ctx, 500'000ULL, 450'000ULL).has_value());
    // 超过 120s 后恢复自动轮换
    pick = selectSmartStackAutoActive(members, ctx, 600'000ULL, 450'000ULL);
    CHECK(pick.has_value() && *pick == "m-ai");
}

void testQuickPeekStackZOrderDisplayChangeAndWheelPrune() {
    // 1. 速览态下切换叠放卡片必须置顶于暗幕之上，常态落桌面底层，隐藏走 Hide
    CHECK(decideStackVisibilityZOrder(true, true) == StackVisibilityZOrderAction::ShowTopmostAboveBackdrop);
    CHECK(decideStackVisibilityZOrder(true, false) == StackVisibilityZOrderAction::ShowBottom);
    CHECK(decideStackVisibilityZOrder(false, true) == StackVisibilityZOrderAction::Hide);
    CHECK(decideStackVisibilityZOrder(false, false) == StackVisibilityZOrderAction::Hide);

    // 2. 显示器拓扑变更通知：仅在速览激活时返回 true 要求重算暗幕虚拟屏矩形
    QuickPeekState peek;
    CHECK(!peek.onDisplayTopologyChanged());
    CHECK(peek.enter(1000));
    CHECK(peek.onDisplayTopologyChanged());
    CHECK(peek.onBackdropClick(1200));
    CHECK(!peek.onDisplayTopologyChanged());

    // 3. 滚轮控制器 prune 清理已解散叠放组，clearAll 全量清空
    SmartStackWheelController wheel;
    CHECK(wheel.consumeWheel("stack-keep", -120, 1000) == 1);
    CHECK(wheel.consumeWheel("stack-gone", -120, 1000) == 1);
    CHECK(wheel.trackedCount() == 2);

    const std::unordered_set<std::string> alive{"stack-keep"};
    CHECK(wheel.prune(alive) == 1);
    CHECK(wheel.trackedCount() == 1);

    wheel.clearAll();
    CHECK(wheel.trackedCount() == 0);
}

void testPolaroidSingleSourceMinuteTickAndPhotoCache() {
    // 单源辅助函数覆盖 uptime / photoFrame / polaroidMemories，排除非相关组件
    CHECK(widgetUsesUptimeMinuteTick(L"uptime"));
    CHECK(widgetUsesUptimeMinuteTick(L"photoFrame"));
    CHECK(widgetUsesUptimeMinuteTick(L"polaroidMemories"));
    CHECK(!widgetUsesUptimeMinuteTick(L"clock"));
    CHECK(!widgetUsesUptimeMinuteTick(L"music"));

    CHECK(widgetUsesPhotoCacheGeneration(L"photoFrame"));
    CHECK(widgetUsesPhotoCacheGeneration(L"polaroidMemories"));
    CHECK(!widgetUsesPhotoCacheGeneration(L"uptime"));
    CHECK(!widgetUsesPhotoCacheGeneration(L"clock"));

    // 验证 polaroidMemories 通过单源 isUptime 判定在跨分钟边界时哈希时间桶与调度器同步推进
    const auto gran = classifyWidgetSweepGranularity(L"polaroidMemories", L"medium", L"");
    const bool isUptime = widgetUsesUptimeMinuteTick(L"polaroidMemories");
    const LocalClockTime t0{2026, 12, 31, 10, 5, 10, 0, 10'000ULL};
    const LocalClockTime t1{2026, 12, 31, 10, 5, 59, 900, 59'900ULL};
    const LocalClockTime t2{2026, 12, 31, 10, 6, 0, 0, 60'000ULL};
    CHECK(computeTimeBucket(gran, t0, isUptime) == computeTimeBucket(gran, t1, isUptime));
    CHECK(computeTimeBucket(gran, t1, isUptime) != computeTimeBucket(gran, t2, isUptime));
    CHECK(msUntilNextTimeBoundary(gran, t1, isUptime) == 100u);
}

} // namespace

int main() {
    testQuickPeekLifecycle();
    testDragDropToStack();
    testWheelAndStepCycling();
    testContextAutoRotation();
    testQuickPeekStackZOrderDisplayChangeAndWheelPrune();
    testPolaroidSingleSourceMinuteTickAndPhotoCache();
    if (gFailures != 0) {
        std::fprintf(stderr, "desktop_widget_stack_peek_test FAILED (%d)\n", gFailures);
        return 1;
    }
    std::printf("desktop_widget_stack_peek_test PASS\n");
    return 0;
}
