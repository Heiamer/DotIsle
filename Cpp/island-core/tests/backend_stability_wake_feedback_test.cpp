#include "ai_session_routing.h"
#include "host_idle_scheduler.h"
#include "morph.h"
#include "notification_cache.h"
#include "render_lifecycle.h"
#include "settings_merge.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <string>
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

struct FakeSecondarySlot {
    island::render_lifecycle::RenderRecoveryState recovery{
        island::render_lifecycle::RenderRecoveryState::kDefaultSecondaryBackoffMs};
};

struct FakeNoticeItem {
    std::wstring id;
    std::wstring otp;
};

void testSecondaryBackoffWakeScheduling() {
    using namespace island::render_lifecycle;
    using namespace island::host_idle;

    std::map<std::wstring, std::unique_ptr<FakeSecondarySlot>> slots;
    auto getter = [](const auto& kv) -> const RenderRecoveryState* {
        return kv.second ? &kv.second->recovery : nullptr;
    };

    // 1. 无副屏或均正常时返回 nullopt
    check(!computeEarliestBackoffWakeMs(slots, 1000, getter).has_value(),
          "secondary_backoff: empty slots returns nullopt");

    slots[L"MON_A"] = std::make_unique<FakeSecondarySlot>();
    slots[L"MON_B"] = std::make_unique<FakeSecondarySlot>();
    slots[L"MON_NULL"] = nullptr;
    check(!computeEarliestBackoffWakeMs(slots, 1000, getter).has_value(),
          "secondary_backoff: healthy slots and null slot return nullopt");

    // 2. 多副屏处于不同退避窗口，选取最早到期时间
    const uint64_t nextA = slots[L"MON_A"]->recovery.recordFailure(1000, kHrDxgiDeviceRemoved); // 1000 + 100 = 1100
    (void)slots[L"MON_B"]->recovery.recordFailure(1000, kHrDxgiDeviceReset);                    // 1000 + 100 = 1100
    const uint64_t nextB = slots[L"MON_B"]->recovery.recordFailure(1020, kHrDxgiDeviceReset);   // 1020 + 200 = 1220
    const auto earliest = computeEarliestBackoffWakeMs(slots, 1050, getter);
    check(earliest.has_value() && *earliest == nextA && nextA < nextB,
          "secondary_backoff: selects earliest active backoff deadline across multiple monitors");

    // 3. 与主事件循环 host_idle::computeLoopWaitPlan 联动：主屏空闲 + 副屏退避 -> 武装 WaitableTimer
    LoopWaitInput waitIn{};
    waitIn.nowNs = 1'050'000'000LL;
    const uint64_t waitMs = *earliest - 1050u;
    waitIn.hasRenderRetry = true;
    waitIn.renderRetryNs = waitIn.nowNs + static_cast<std::int64_t>(waitMs) * 1'000'000LL;
    const auto planDuringBackoff = computeLoopWaitPlan(waitIn);
    check(planDuringBackoff.armWaitableTimer && planDuringBackoff.timerDelayNs == 50'000'000LL &&
              planDuringBackoff.msgWaitTimeoutMs == kInfiniteWaitMs,
          "secondary_backoff: arms exact 50ms WaitableTimer when main is idle and secondary is in backoff");

    // 4. 到期后 MON_A 恢复成功，仅剩 MON_B 处于退避；随后 MON_B 也恢复 -> 回到 INFINITE 零轮询
    slots[L"MON_A"]->recovery.recordSuccess();
    const auto afterARecovered = computeEarliestBackoffWakeMs(slots, 1120, getter);
    check(afterARecovered.has_value() && *afterARecovered == nextB,
          "secondary_backoff: advances to next remaining monitor after first recovers");

    slots[L"MON_B"]->recovery.recordSuccess();
    const auto afterAllRecovered = computeEarliestBackoffWakeMs(slots, 1250, getter);
    check(!afterAllRecovered.has_value(),
          "secondary_backoff: returns nullopt once all secondary monitors recover");

    LoopWaitInput idleIn{};
    idleIn.nowNs = 1'250'000'000LL;
    const auto idlePlan = computeLoopWaitPlan(idleIn);
    check(!idlePlan.armWaitableTimer && idlePlan.msgWaitTimeoutMs == kInfiniteWaitMs,
          "secondary_backoff: returns to INFINITE sleep once secondary backoff clears");
}

void testAiSessionActionFeedback() {
    using namespace island::ai_session::routing;

    // 1. Respond 失败（审批超时/会话过期）：必须发布明确失败反馈
    {
        const auto fb = evaluateActionFeedback(
            ActionFeedbackKind::Respond, "sess-42", false, "审批请求已超时，请回到终端确认");
        check(fb.shouldPublish && fb.feedbackId == "ai_session:sess-42" &&
                  fb.message == "审批请求已超时，请回到终端确认" && fb.durationMs == 2600,
              "ai_feedback: respond failure publishes explicit timeout message");
    }

    // 2. Respond 失败且底层消息为空：兜底非空中文提示
    {
        const auto fb = evaluateActionFeedback(ActionFeedbackKind::Respond, "sess-43", false, "   ");
        check(fb.shouldPublish && fb.feedbackId == "ai_session:sess-43" && !fb.message.empty(),
              "ai_feedback: respond failure with empty message falls back to non-empty reason");
    }

    // 3. Respond 成功：正常发布反馈
    {
        const auto fb = evaluateActionFeedback(ActionFeedbackKind::Respond, "sess-44", true, "已批准");
        check(fb.shouldPublish && fb.feedbackId == "ai_session:sess-44" && fb.message == "已批准",
              "ai_feedback: respond success publishes confirmation message");
    }

    // 4. Focus 失败（窗口已关闭/句柄失效）：必须发布失败反馈，杜绝静默吞错
    {
        const auto fb = evaluateActionFeedback(
            ActionFeedbackKind::Focus, "sess-45", false, "目标终端窗口已关闭");
        check(fb.shouldPublish && fb.feedbackId == "ai_session:sess-45" &&
                  fb.message == "目标终端窗口已关闭",
              "ai_feedback: focus failure publishes explicit closed-window reason");
    }

    // 5. Focus 失败且消息为空：兜底明确中文失败提示
    {
        const auto fb = evaluateActionFeedback(ActionFeedbackKind::Focus, "sess-46", false, "");
        check(fb.shouldPublish && fb.feedbackId == "ai_session:sess-46" && !fb.message.empty(),
              "ai_feedback: focus failure with empty message falls back to default reason");
    }

    // 6. Focus 成功：安静切换不弹出冗余提示
    {
        const auto fb = evaluateActionFeedback(ActionFeedbackKind::Focus, "sess-47", true, "已切换");
        check(!fb.shouldPublish, "ai_feedback: focus success stays quiet");
    }
}

void testNotificationHonestStatusAndOtpQueue() {
    using namespace island;

    // 1. Shell Hook 失败时绝不能宣称“已启用任务栏”
    {
        const auto msgWpn = buildNotificationStatusMessage(NotificationFallbackMode::WpnDb, false, 5);
        const auto msgDenied = buildNotificationStatusMessage(NotificationFallbackMode::Denied, false, 1400);
        const auto msgUnavail = buildNotificationStatusMessage(NotificationFallbackMode::Unavailable, false, 87);
        check(msgWpn.find(L"已启用任务栏") == std::wstring::npos && msgWpn.find(L"任务栏实时监听") == std::wstring::npos &&
                  msgWpn.find(L"5") != std::wstring::npos,
              "notifications_status: WpnDb with shellHookReady=false honestly reports failure and error code");
        check(msgDenied.find(L"仅启用任务栏") == std::wstring::npos && msgDenied.find(L"1400") != std::wstring::npos,
              "notifications_status: Denied with shellHookReady=false does not falsely claim taskbar hook");
        check(msgUnavail.find(L"已启用任务栏") == std::wstring::npos && msgUnavail.find(L"87") != std::wstring::npos,
              "notifications_status: Unavailable with shellHookReady=false honestly reports hook init failure");
    }

    // 2. Shell Hook 成功时正常报告已启用任务栏监听
    {
        const auto msgWpn = buildNotificationStatusMessage(NotificationFallbackMode::WpnDb, true, 0);
        const auto msgUnavail = buildNotificationStatusMessage(NotificationFallbackMode::Unavailable, true, 0);
        check(msgWpn.find(L"任务栏实时监听") != std::wstring::npos &&
                  msgUnavail.find(L"已启用任务栏") != std::wstring::npos,
              "notifications_status: shellHookReady=true reports active taskbar listener");
    }

    // 3. 队满 8 条普通通知时，新验证码通知淘汰最旧普通通知并累计 droppedCount
    {
        std::deque<FakeNoticeItem> q;
        uint64_t dropped = 0;
        auto isOtp = [](const FakeNoticeItem& item) { return !item.otp.empty(); };
        for (int i = 0; i < 8; ++i) {
            const auto out = enqueueNoticeWithOtpPriority(
                q, FakeNoticeItem{L"normal-" + std::to_wstring(i), L""}, kMaxNotificationQueueSize, dropped, isOtp);
            check(out == NoticeEnqueueOutcome::Enqueued, "notifications_queue: normal enqueued while under limit");
        }
        check(q.size() == 8 && dropped == 0, "notifications_queue: full with 8 normal items and 0 drops");

        // 再来一条普通通知 -> 被丢弃
        const auto dropNormal = enqueueNoticeWithOtpPriority(
            q, FakeNoticeItem{L"normal-extra", L""}, kMaxNotificationQueueSize, dropped, isOtp);
        check(dropNormal == NoticeEnqueueOutcome::DroppedNormalWhenFull && q.size() == 8 && dropped == 1,
              "notifications_queue: incoming normal notice dropped when queue full");

        // 新来一条验证码通知 -> 淘汰 normal-0，保留验证码
        const auto otpRes = enqueueNoticeWithOtpPriority(
            q, FakeNoticeItem{L"otp-1", L"482910"}, kMaxNotificationQueueSize, dropped, isOtp);
        check(otpRes == NoticeEnqueueOutcome::EvictedNonOtpForOtp && q.size() == 8 && dropped == 2 &&
                  q.front().id == L"normal-1" && q.back().id == L"otp-1" && q.back().otp == L"482910",
              "notifications_queue: OTP evicts oldest normal notice when full");
    }

    // 4. 队列头部已是验证码时，新验证码跳过头部验证码并淘汰最旧非验证码通知
    {
        std::deque<FakeNoticeItem> q;
        uint64_t dropped = 0;
        auto isOtp = [](const FakeNoticeItem& item) { return !item.otp.empty(); };
        (void)enqueueNoticeWithOtpPriority(q, FakeNoticeItem{L"otp-head", L"111111"}, 8, dropped, isOtp);
        for (int i = 0; i < 7; ++i) {
            (void)enqueueNoticeWithOtpPriority(q, FakeNoticeItem{L"norm-" + std::to_wstring(i), L""}, 8, dropped, isOtp);
        }
        const auto res = enqueueNoticeWithOtpPriority(q, FakeNoticeItem{L"otp-new", L"222222"}, 8, dropped, isOtp);
        check(res == NoticeEnqueueOutcome::EvictedNonOtpForOtp && q.size() == 8 && dropped == 1 &&
                  q[0].id == L"otp-head" && q[1].id == L"norm-1" && q.back().id == L"otp-new",
              "notifications_queue: OTP skips existing OTP at front and evicts oldest non-OTP");
    }

    // 5. 队列全部为验证码时保持有界并累计 droppedCount
    {
        std::deque<FakeNoticeItem> q;
        uint64_t dropped = 0;
        auto isOtp = [](const FakeNoticeItem& item) { return !item.otp.empty(); };
        for (int i = 0; i < 8; ++i) {
            (void)enqueueNoticeWithOtpPriority(q, FakeNoticeItem{L"otp-" + std::to_wstring(i), L"999999"}, 8, dropped, isOtp);
        }
        const auto res = enqueueNoticeWithOtpPriority(q, FakeNoticeItem{L"otp-9", L"888888"}, 8, dropped, isOtp);
        check(res == NoticeEnqueueOutcome::DroppedOtpWhenAllOtp && q.size() == 8 && dropped == 1,
              "notifications_queue: all-OTP full queue remains bounded and increments droppedCount");
    }
}

void testIslandMotionPolicyAndFrames() {
    using namespace island;
    using settings_merge::computeIslandAnimationEnabled;
    const bool animate = computeIslandAnimationEnabled(true, false);
    check(animate && !settings_merge::computeEffectiveAnimationEnabled(true, false, true),
          "island stays animated when Windows client-area animation is off");
    check(!computeIslandAnimationEnabled(false, false) &&
          !computeIslandAnimationEnabled(true, true) && !computeIslandAnimationEnabled(false, true),
          "both explicit app opt-outs still disable motion");
    const MorphRect small{140., 8., 220., 42.};
    const MorphRect large{48., 8., 404., 168.};
    IslandMorph m;
    m.transition(small, 21., 0., 0., 0., MorphMode::Card, large, 28., 0., animate, 480.);
    const auto mid = m.presentation(.064, 500., 240.);
    check(m.tick(.064) && mid.rect.w > small.w && mid.rect.w < large.w &&
          mid.rect.h > small.h && mid.rect.h < large.h, "expand has intermediate frames");
    m.transition(mid.rect, mid.radius, 0., 0., mid.cardMix, MorphMode::Normal,
                 small, 21., .064, animate, 360.);
    const auto reverse = m.presentation(.064, 500., 240.);
    check(std::abs(reverse.rect.w - mid.rect.w) < .01 && m.tick(.096),
          "interrupted expansion reverses continuously");
    check(!m.tick(2.), "collapse settles without sustaining a render loop");
    m.transition(small, 21., 0., 0., 0., MorphMode::Card, large, 28., 3.,
                 computeIslandAnimationEnabled(true, true), 480.);
    check(!m.tick(3.016), "explicit reduced motion snaps instead of animating");
}

void testCardOpeningGeometry() {
    using namespace island;
    constexpr MorphRect card{218., 14., 404., 168.};
    constexpr MorphRect capsule{310., 14., 220., 42.};
    constexpr MorphRect music{140., 14., 560., 192.};
    constexpr double radius = 28.;

    // 按宿主顺序逐帧刷新目标、推进动画，直至切回最终几何。宽长条进卡时宽度减小、高度增大。
    auto converges = [&](IslandMorph& morph, MorphRect from, double fromRadius, double start) {
        const std::array goal{card.x, card.y, card.w, card.h, radius};
        std::array previous{from.x, from.y, from.w, from.h, fromRadius};
        constexpr int fps = 240;
        constexpr double epsilon = 1e-6;
        for (int frame = 0; frame <= 2 * fps; ++frame) {
            const double now = start + static_cast<double>(frame) / fps;
            morph.updateTarget(card, radius, now);
            if (!morph.tick(now)) {
                for (std::size_t i = 0; i < goal.size(); ++i) {
                    if (std::abs(previous[i] - goal[i]) > 0.05) return false;
                }
                return frame > 1 && !morph.active();
            }
            const auto p = morph.presentation(now, 840., 310.);
            const std::array current{p.rect.x, p.rect.y, p.rect.w, p.rect.h, p.radius};
            for (std::size_t i = 0; i < goal.size(); ++i) {
                if (frame == 0 && std::abs(current[i] - previous[i]) > epsilon) return false;
                if (!(current[i] >= std::min(previous[i], goal[i]) - epsilon &&
                      current[i] <= std::max(previous[i], goal[i]) + epsilon)) return false;
            }
            previous = current;
        }
        return false;
    };

    auto opens = [&](MorphRect from, double fromStrip, double fromMini) {
        IslandMorph morph;
        morph.transition(from, from.h / 2., fromStrip, fromMini, 0., MorphMode::Card,
                         card, radius, 0., true, 480.);
        return converges(morph, from, from.h / 2., 0.);
    };
    check(opens(capsule, 0., 0.), "胶囊展开为卡片时无回摆");
    check(opens({64., 14., 712., 34.}, 0., 0.), "常驻长条收窄为卡片时无回摆");
    check(opens({346., 14., 148., 14.}, 0., 1.), "迷你胶囊展开为卡片时无回摆");
    check(opens({392., 3., 56., 5.}, 1., 0.), "隐藏细条展开为卡片时无回摆");

    // 收起中重开时速度反向，展开中换成更近的目标时速度可能过大。
    IslandMorph reopen;
    reopen.transition(card, radius, 0., 0., 1., MorphMode::Normal, capsule, 21., 0., true, 440.);
    const auto closing = reopen.presentation(.068, 840., 310.);
    reopen.transition(closing.rect, closing.radius, 0., 0., closing.cardMix, MorphMode::Card,
                      card, radius, .068, true, 480.);
    check(closing.active && converges(reopen, closing.rect, closing.radius, .068),
          "收起途中重新展开时立即转向并平稳停下");

    IslandMorph resize;
    resize.transition(capsule, 21., 0., 0., 0., MorphMode::Card, music, radius, 0., true, 480.);
    const auto opening = resize.presentation(.086, 840., 310.);
    check(opening.active && opening.rect.w < card.w && converges(resize, opening.rect, opening.radius, .086),
          "展开途中切换到较近的目标时无过冲");
}

void testSystemReduceMotionAnimationMerge() {
    testIslandMotionPolicyAndFrames();
    using island::settings_merge::computeEffectiveAnimationEnabled;

    check(computeEffectiveAnimationEnabled(true, false, false),
          "reduce_motion: Animation=true, userReduce=false, sysReduce=false -> animation enabled");
    check(!computeEffectiveAnimationEnabled(true, false, true),
          "reduce_motion: system SPI_GETCLIENTAREAANIMATION=FALSE disables animation without mutating prefs");
    check(!computeEffectiveAnimationEnabled(true, true, false),
          "reduce_motion: explicit ReduceMotionEnabled=true disables animation");
    check(!computeEffectiveAnimationEnabled(true, true, true),
          "reduce_motion: both user and system reduce motion disable animation");
    check(!computeEffectiveAnimationEnabled(false, false, false),
          "reduce_motion: Animation=false stays disabled when system allows animation");
    check(!computeEffectiveAnimationEnabled(false, false, true),
          "reduce_motion: Animation=false stays disabled when system reduces motion");
    check(!computeEffectiveAnimationEnabled(false, true, false),
          "reduce_motion: Animation=false + userReduce=true stays disabled");
    check(!computeEffectiveAnimationEnabled(false, true, true),
          "reduce_motion: all disabled stays disabled");
}

} // namespace

int main() {
    testSecondaryBackoffWakeScheduling();
    testAiSessionActionFeedback();
    testNotificationHonestStatusAndOtpQueue();
    testSystemReduceMotionAnimationMerge();
    testCardOpeningGeometry();

    std::printf("\nSummary: passed=%d failed=%d\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
