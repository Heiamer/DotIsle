#include "desktop_widget_stack_peek_core.h"
#include "desktop_widget_sync.h"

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

    // 关闭智能上下文轮换开关后，不自动切卡
    CHECK(!selectSmartStackAutoActive(members, ctx, 600'000ULL, 0ULL, 120'000ULL, false).has_value());
}

void testStackManagementAndArrange() {
    // 1. 同尺寸未锁定允许合并，不同尺寸或锁定禁止合并
    CHECK(canMergeIntoStack("a", "small", "b", "small", false));
    CHECK(!canMergeIntoStack("a", "small", "a", "small", false));
    CHECK(!canMergeIntoStack("a", "small", "b", "medium", false));
    CHECK(!canMergeIntoStack("a", "small", "b", "small", true));

    // 2. 叠放成员上移/下移重排
    std::vector<SmartStackAutoCandidate> members{
        {"w1", "clock", 0},
        {"w2", "music", 1},
        {"w3", "weather", 2},
    };
    const auto movedUp = reorderStackMembers(members, "w2", -1);
    CHECK(movedUp.size() == 3);
    CHECK(movedUp[0].id == "w2" && movedUp[0].stackOrder == 0);
    CHECK(movedUp[1].id == "w1" && movedUp[1].stackOrder == 1);
    CHECK(movedUp[2].id == "w3" && movedUp[2].stackOrder == 2);

    std::vector<SmartStackAutoCandidate> afterUp{
        {"w2", "music", 0},
        {"w1", "clock", 1},
        {"w3", "weather", 2},
    };
    const auto movedDown = reorderStackMembers(afterUp, "w2", 1);
    CHECK(movedDown.size() == 3);
    CHECK(movedDown[0].id == "w1" && movedDown[0].stackOrder == 0);
    CHECK(movedDown[1].id == "w2" && movedDown[1].stackOrder == 1);

    // 3. 叠放感知整理：跳过隐藏成员
    const std::vector<ArrangeWidgetEntry> entries{
        {"w-lock", "", true, true},
        {"w-lead", "s1", true, false},
        {"w-hide", "s1", false, false},
        {"w-solo", "", true, false},
    };
    const auto filtered = filterWidgetsForArrange(entries);
    CHECK(filtered.lockedIds.size() == 1 && filtered.lockedIds[0] == "w-lock");
    CHECK(filtered.movableIds.size() == 2);
    CHECK(filtered.movableIds[0] == "w-lead" && filtered.movableIds[1] == "w-solo");

    // 4. 整理后同步隐藏成员坐标与目标显示器
    const auto syncs = computeStackFollowerSync("w-lead", "s1", 240, 120, "DISP-2", entries);
    CHECK(syncs.size() == 1);
    CHECK(syncs[0].id == "w-hide" && syncs[0].x == 240 && syncs[0].y == 120 && syncs[0].targetDisplay == "DISP-2");
}

} // namespace

int main() {
    testQuickPeekLifecycle();
    testDragDropToStack();
    testWheelAndStepCycling();
    testContextAutoRotation();
    testStackManagementAndArrange();
    if (gFailures != 0) {
        std::fprintf(stderr, "desktop_widget_stack_peek_test FAILED (%d)\n", gFailures);
        return 1;
    }
    std::printf("desktop_widget_stack_peek_test PASS\n");
    return 0;
}
