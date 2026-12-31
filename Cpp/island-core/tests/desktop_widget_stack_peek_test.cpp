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
    CHECK(!peek.pulseBaselineInitialized());

    // 首帧仅记录历史脉冲基线，不误弹全屏遮罩
    CHECK(!peek.applyExternalPulse(5, 900));
    CHECK(peek.pulseBaselineInitialized());
    CHECK(peek.seenPulseSeq() == 5ULL);
    CHECK(!peek.isActive());

    // 外部脉冲 6：进入顶层速览
    CHECK(peek.applyExternalPulse(6, 1000));
    CHECK(peek.isActive());
    CHECK(peek.wantsTopmost());
    CHECK(peek.bypassOcclusionSleep());
    CHECK(peek.backdropAlpha() > 0.2f);

    // 重复相同脉冲不触发翻转
    CHECK(!peek.applyExternalPulse(6, 1050));
    CHECK(peek.isActive());

    // Esc 退出
    CHECK(peek.onEscapeKey(1300));
    CHECK(!peek.isActive());
    CHECK(peek.lastExitReason() == QuickPeekExitReason::EscapeKey);

    // 脉冲 7 再次进入，点击暗背景退出
    CHECK(peek.applyExternalPulse(7, 1600));
    CHECK(peek.isActive());
    CHECK(peek.onBackdropClick(1900));
    CHECK(!peek.isActive());
    CHECK(peek.lastExitReason() == QuickPeekExitReason::BackdropClick);

    // 锁屏/挂起自动退出
    CHECK(peek.enter(2000));
    CHECK(peek.onSessionSuspended(2100));
    CHECK(!peek.isActive());
    CHECK(peek.lastExitReason() == QuickPeekExitReason::SessionSuspended);

    // 失焦（Alt+Tab / Win 键）自动退出
    CHECK(peek.enter(2200));
    CHECK(peek.onFocusLost(2300));
    CHECK(!peek.isActive());
    CHECK(peek.lastExitReason() == QuickPeekExitReason::FocusLost);

    // 120ms 防抖保护
    CHECK(peek.toggle(2500));
    CHECK(peek.isActive());
    CHECK(!peek.toggle(2550));
    CHECK(peek.isActive());
    CHECK(peek.toggle(2700));
    CHECK(!peek.isActive());
}

void testQuickPeekReconcileAndStackHelpers() {
    QuickPeekState peek;
    // 首帧带历史脉冲 3 -> 吸收基线不弹遮罩
    auto p0 = reconcileQuickPeekFrame(peek, true, 2u, 3ULL, 1000ULL, false);
    CHECK(!p0.changed && !p0.backdropVisible && !peek.isActive());

    // 新脉冲 4 -> 进入速览
    auto p1 = reconcileQuickPeekFrame(peek, true, 2u, 4ULL, 1100ULL, false);
    CHECK(p1.changed && p1.backdropVisible && p1.promoteVisibleWidgetsTopmost && peek.isActive());

    // 速览态下叠放翻页出现新可见组件 -> 需要置顶提升
    auto p2 = reconcileQuickPeekFrame(peek, true, 2u, 4ULL, 1200ULL, true);
    CHECK(!p2.changed && p2.backdropVisible && p2.promoteVisibleWidgetsTopmost);

    // 关闭小组件系统 -> 单帧强制退出速览并隐藏遮罩
    auto p3 = reconcileQuickPeekFrame(peek, false, 0u, 4ULL, 1300ULL, false);
    CHECK(p3.changed && !p3.backdropVisible && p3.restoreBottomZOrder && !peek.isActive());
    CHECK(peek.lastExitReason() == QuickPeekExitReason::Disabled);

    // 叠放感知整理：同 stackId 仅代表项参与碰撞占位，隐藏成员跟随代表项
    std::vector<StackArrangeItem> arrangeItems{
        {"solo-1", "", true, false, 160, 160},
        {"st-a", "stack-1", false, false, 160, 160},
        {"st-b", "stack-1", true, false, 160, 160},
        {"st-c", "stack-1", false, false, 160, 160},
        {"lk-a", "stack-lk", true, false, 160, 160},
        {"lk-b", "stack-lk", false, true, 160, 160},
    };
    const auto plan = planStackAwareArrange(arrangeItems);
    CHECK(plan.movableRepresentativeIds.size() == 2u);
    CHECK(plan.lockedRepresentativeIds.size() == 1u);
    CHECK(plan.followerToRepresentative.at("st-a") == "st-b");
    CHECK(plan.followerToRepresentative.at("st-c") == "st-b");
    CHECK(plan.followerToRepresentative.at("lk-b") == "lk-a");

    // 叠放尺寸一致性：全员支持 large -> 同步全组；存在不支持 large -> 目标移出叠放
    const std::vector<StackSizeMember> allSupport{
        {"w1", "clock", "s1"},
        {"w2", "weather", "s1"},
    };
    const auto sp1 = planStackSizeChange(allSupport, "w1", "s1", "large");
    CHECK(sp1.syncAllMembers && !sp1.ungroupTarget && sp1.syncedMemberIds.size() == 2u);

    const std::vector<StackSizeMember> mixedSupport{
        {"w1", "clock", "s2"},
        {"w2", "volumeSlider", "s2"},
    };
    const auto sp2 = planStackSizeChange(mixedSupport, "w1", "s2", "large");
    CHECK(!sp2.syncAllMembers && sp2.ungroupTarget);

    // 悬停状态复位
    WidgetHoverState hs{true, true, 0.82f, 0.14f};
    resetWidgetHoverState(hs);
    CHECK(!hs.hovered && !hs.trackingMouse && hs.cursorNormX == 0.5f && hs.cursorNormY == 0.5f);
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

} // namespace

int main() {
    testQuickPeekLifecycle();
    testQuickPeekReconcileAndStackHelpers();
    testDragDropToStack();
    testWheelAndStepCycling();
    testContextAutoRotation();
    if (gFailures != 0) {
        std::fprintf(stderr, "desktop_widget_stack_peek_test FAILED (%d)\n", gFailures);
        return 1;
    }
    std::printf("desktop_widget_stack_peek_test PASS\n");
    return 0;
}
