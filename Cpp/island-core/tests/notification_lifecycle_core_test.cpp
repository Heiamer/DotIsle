#include "notification_lifecycle_core.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace island::notification_lifecycle;

namespace {

int g_passed = 0;
int g_failures = 0;

void check(bool cond, const char* msg) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failures;
        std::fprintf(stderr, "[FAIL] %s\n", msg);
    }
}

void testOtpDequeuePreservation() {
    // 1. 已提取 6 位验证码绝不被当前时间覆写
    check(prepareDequeuedNoticeValue(L"482910", L"14:35") == L"482910",
          "6-digit OTP must be preserved instead of overwritten by clock");
    check(prepareDequeuedNoticeValue(L"1234", L"09:00") == L"1234",
          "4-digit OTP must be preserved");
    check(prepareDequeuedNoticeValue(L"12345678", L"23:59") == L"12345678",
          "8-digit OTP must be preserved");

    // 2. 非验证码通知（value 为空）正常回填当前时间
    check(prepareDequeuedNoticeValue(L"", L"14:35") == L"14:35",
          "empty notice value should fall back to current clock");

    // 3. 验证码识别与停留时间
    check(isVerificationCodeValue(L"482910"), "482910 is a valid verification code");
    check(!isVerificationCodeValue(L"14:35"), "clock string is not a verification code");
    check(!isVerificationCodeValue(L"123"), "3-digit string is not a verification code");
    check(!isVerificationCodeValue(L"123456789"), "9-digit string is not a verification code");
    check(noticeDisplayDurationMs(L"482910") == 8000ULL, "OTP notice gets 8000ms display window");
    check(noticeDisplayDurationMs(L"14:35") == 5000ULL, "normal notice gets 5000ms display window");
}

void testAppMuteBlocklist() {
    std::vector<std::wstring> blocked;
    bool blacklistEnabled = false;

    // 1. 首次静音优先采用 appId 并自动开启黑名单
    const auto r1 = applyAppMuteToBlocklist(blocked, blacklistEnabled, L"Microsoft.WindowsStore_8wekyb3d8bbwe!App", L"Microsoft Store");
    check(r1.applied && !r1.alreadyMuted, "first mute should apply");
    check(blacklistEnabled, "muting an app must enable NotificationBlacklistEnabled");
    check(blocked.size() == 1 && blocked[0] == L"Microsoft.WindowsStore_8wekyb3d8bbwe!App",
          "blocklist stores primary appId");

    // 2. 大小写无关幂等去重
    const auto r2 = applyAppMuteToBlocklist(blocked, blacklistEnabled, L"microsoft.windowsstore_8wekyb3d8bbwe!app", L"Microsoft Store");
    check(r2.applied && r2.alreadyMuted, "duplicate mute (case-insensitive) must be idempotent");
    check(blocked.size() == 1, "blocklist must not duplicate muted app");

    // 3. appId 为空时回退到 appName
    const auto r3 = applyAppMuteToBlocklist(blocked, blacklistEnabled, L"   ", L"微信");
    check(r3.applied && !r3.alreadyMuted && r3.mutedToken == L"微信",
          "empty appId falls back to appName");
    check(blocked.size() == 2, "blocklist grows to 2");

    // 4. 两者皆空拒绝
    const auto r4 = applyAppMuteToBlocklist(blocked, blacklistEnabled, L"", L"   ");
    check(!r4.applied, "empty appId and appName must be rejected");
}

void testPermissionBackoffReset() {
    PermissionBackoffState st{};
    st.accessRequested = true;
    st.scheduleDeniedBackoff(10000ULL, 15000ULL);
    check(st.shouldSkipPoll(15000ULL, false), "poll skipped during 15s denied backoff");
    check(!st.shouldSkipPoll(25000ULL, false), "poll allowed after backoff expires");

    // 手动刷新必须立即重置退避计时与请求门闩
    st.resetForManualRefresh();
    check(!st.shouldSkipPoll(15000ULL, false), "manual refresh immediately allows poll");
    check(!st.accessRequested, "manual refresh resets one-shot RequestAccessAsync gate");
}

void testInboxSelectionAndNoticePopupMuteHit() {
    const std::vector<std::wstring> visible{L"n-1", L"n-2", L"n-3"};
    check(resolveInboxSelectedIndex(visible, L"") == 0, "empty selection defaults to first");
    check(resolveInboxSelectedIndex(visible, L"n-2") == 1, "existing selection resolves exact index");
    check(resolveInboxSelectedIndex(visible, L"n-deleted") == 0, "deleted selection safely falls back to 0");
    check(resolveInboxSelectedIndex({}, L"n-1") == -1, "empty list returns -1");
    check(nextInboxSelectionIndex(0, 3) == 1, "next index advances 0 -> 1");
    check(nextInboxSelectionIndex(2, 3) == 0, "next index wraps 2 -> 0");

    check(canShowNoticePopupMuteButton(false, false, true), "standard app notice shows mute button");
    check(!canShowNoticePopupMuteButton(true, false, true), "device capsule never shows mute button");
    check(!canShowNoticePopupMuteButton(false, true, true), "otp popup never shows mute button");
    check(!canShowNoticePopupMuteButton(false, false, false), "empty source id hides mute button");

    const auto closeBox = computeNoticePopupCloseButtonBox(404.f, 92.f);
    const auto muteBox = computeNoticePopupMuteButtonBox(404.f, 92.f);
    check(muteBox.left + muteBox.width < closeBox.left, "mute button sits cleanly left of close button");
    check(hitTestNoticePopupAction(404.f, 92.f, closeBox.left + 16.f, closeBox.top + 16.f, true) == NoticePopupHit::Close,
          "close box hits Close");
    check(hitTestNoticePopupAction(404.f, 92.f, muteBox.left + 16.f, muteBox.top + 16.f, true) == NoticePopupHit::MuteApp,
          "mute box hits MuteApp when enabled");
    check(hitTestNoticePopupAction(404.f, 92.f, muteBox.left + 16.f, muteBox.top + 16.f, false) == NoticePopupHit::Body,
          "mute box falls through to Body when disabled");
    check(hitTestNoticePopupAction(404.f, 92.f, 100.f, 46.f, true) == NoticePopupHit::Body,
          "body area hits Body");
}

} // namespace

int main() {
    testOtpDequeuePreservation();
    testAppMuteBlocklist();
    testPermissionBackoffReset();
    testInboxSelectionAndNoticePopupMuteHit();
    if (g_failures != 0) {
        std::fprintf(stderr, "notification_lifecycle_core_test: FAILED (%d failures, %d passed)\n", g_failures, g_passed);
        return 1;
    }
    std::printf("notification_lifecycle_core_test: ALL %d CHECKS PASSED\n", g_passed);
    return 0;
}
