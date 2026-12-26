#include "accessibility_core.h"
#include "audio_output_core.h"
#include "calendar_sync.h"
#include "launch_target_security.h"
#include "notification_cache.h"
#include "notification_core.h"
#include "usb_system_core.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#ifndef _WIN32
// Linux 跨平台单测需要 persistent::Config::defaults() 的最小桩（persistent.cpp 仅在 WIN32 编译）
namespace island::persistent {
Config Config::defaults() {
    return Config{};
}
}  // namespace island::persistent
#endif

namespace {

int g_failures = 0;

#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      ++g_failures;                                                          \
    }                                                                        \
  } while (0)

void testVerificationCodeDequeueAndUiaChain() {
    using namespace island::notification_core;

    // 1. 验证码提取：中文/英文/4-8位数字与非验证码负向用例
    CHECK(extractVerificationCodeCore(L"【点屿】您的登录验证码为 482910，5分钟内有效") == L"482910");
    CHECK(extractVerificationCodeCore(L"Security OTP code: 7391") == L"7391");
    CHECK(extractVerificationCodeCore(L"动态码 12345678 请勿泄露") == L"12345678");
    CHECK(extractVerificationCodeCore(L"今天 10:30 开产品评审会，会议室 302") == L"");
    CHECK(extractVerificationCodeCore(L"您的验证码 123 太短无效") == L"");
    CHECK(extractVerificationCodeCore(L"") == L"");

    // 2. 出队字段映射：严禁将已提取验证码覆写为当前时间
    CHECK(resolveDequeuedNoticeValue(L"482910", L"10:25") == L"482910");
    CHECK(resolveDequeuedNoticeValue(L"7391", L"10:25") == L"7391");
    CHECK(resolveDequeuedNoticeValue(L"12345678", L"10:25") == L"12345678");
    // 普通通知（无验证码或非法格式）回填当前时钟
    CHECK(resolveDequeuedNoticeValue(L"", L"10:25") == L"10:25");
    CHECK(resolveDequeuedNoticeValue(L"10:24", L"10:25") == L"10:25");
    CHECK(resolveDequeuedNoticeValue(L"已连接", L"10:25") == L"10:25");
    CHECK(resolveDequeuedNoticeValue(L"123456789", L"10:25") == L"10:25");

    // 3. 收件箱验证码解析：优先保留已落盘真实验证码，零假值兜底
    CHECK(resolveInboxVerificationCode(L"654321", L"安全中心", L"正文被截断不含数字") == L"654321");
    CHECK(resolveInboxVerificationCode(L"", L"登录验证", L"您的校验码：908172") == L"908172");
    CHECK(resolveInboxVerificationCode(L"10:25", L"日历", L"普通日程提醒") == L"");

    // 4. 全链路模拟：入队（OTP 优先）-> 出队（保留真实验证码）-> UIA 语义树文本暴露
    std::deque<island::Activity> queue;
    uint64_t dropped = 0;
    for (int i = 0; i < 8; ++i) {
        island::Activity normal;
        normal.card = island::Card::notice;
        normal.id = L"NormalApp";
        normal.title = L"普通应用";
        normal.detail = L"普通通知 " + std::to_wstring(i);
        island::enqueueNoticeWithOtpPriority(
            queue, std::move(normal), island::kMaxNotificationQueueSize, dropped,
            [](const island::Activity& a) { return !a.value.empty(); });
    }
    island::Activity otpCard;
    otpCard.card = island::Card::notice;
    otpCard.id = L"BankApp";
    otpCard.title = L"银行通知";
    otpCard.detail = L"您的验证码 482910，5 分钟内有效";
    otpCard.value = extractVerificationCodeCore(otpCard.detail);
    CHECK(otpCard.value == L"482910");
    auto outcome = island::enqueueNoticeWithOtpPriority(
        queue, std::move(otpCard), island::kMaxNotificationQueueSize, dropped,
        [](const island::Activity& a) { return !a.value.empty(); });
    CHECK(outcome == island::NoticeEnqueueOutcome::EvictedNonOtpForOtp);
    CHECK(dropped == 1);

    // 取出队尾验证码卡片并模拟 model.cpp 出队映射
    island::Activity dequeued = queue.back();
    dequeued.value = resolveDequeuedNoticeValue(dequeued.value, L"14:30");
    CHECK(dequeued.value == L"482910");

    island::accessibility::IslandAccessibilitySnapshot snap{};
    snap.activity = std::make_shared<island::Activity>(dequeued);
    snap.visible = true;
    snap.frameWidthDip = 404.f;
    snap.frameHeightDip = 94.f;
    const auto tree = island::accessibility::buildSemanticTree(snap);
    const auto* primary = tree.findByAutomationId(L"dotisle.notice.activate");
    CHECK(primary != nullptr);
    if (primary) {
        CHECK(primary->name == L"复制验证码 482910");
        CHECK(primary->actionKind == island::accessibility::NodeActionKind::NoticeActivate);
    }
}

void testRegistryFilterMuteListAndPermissionWhitelist() {
    using namespace island::notification_core;

    // 1. Windows 注册表按应用通知开关路径构造与防穿越
    auto sub = buildWindowsAppNotificationRegSubkey(L"Microsoft.Windows.Shell.RunDialog");
    CHECK(sub.has_value());
    if (sub) {
        CHECK(*sub == L"Software\\Microsoft\\Windows\\CurrentVersion\\Notifications\\Settings\\Microsoft.Windows.Shell.RunDialog");
    }
    CHECK(!buildWindowsAppNotificationRegSubkey(L"").has_value());
    CHECK(!buildWindowsAppNotificationRegSubkey(L".").has_value());
    CHECK(!buildWindowsAppNotificationRegSubkey(L"..").has_value());
    CHECK(!buildWindowsAppNotificationRegSubkey(L"Evil\\..\\Run").has_value());
    CHECK(!buildWindowsAppNotificationRegSubkey(L"Evil/Sub").has_value());
    CHECK(!buildWindowsAppNotificationRegSubkey(L"Bad\nApp").has_value());
    CHECK(!buildWindowsAppNotificationRegSubkey(std::wstring(301, L'a')).has_value());

    // 2. 注册表 Enabled 值语义：缺省/非0 放行，显式 0 拦截
    CHECK(shouldAllowByWindowsRegistry(std::nullopt));
    CHECK(shouldAllowByWindowsRegistry(1u));
    CHECK(shouldAllowByWindowsRegistry(2u));
    CHECK(!shouldAllowByWindowsRegistry(0u));

    // 3. 静音应用列表去重、修剪与容量上限
    std::vector<std::wstring> blocked;
    std::wstring canonical;
    CHECK(addMutedAppId(blocked, L"  WeChat  ", &canonical) == MuteAppStatus::Added);
    CHECK(canonical == L"WeChat");
    CHECK(blocked.size() == 1);
    CHECK(addMutedAppId(blocked, L"wechat", &canonical) == MuteAppStatus::AlreadyMuted);
    CHECK(blocked.size() == 1);
    CHECK(addMutedAppId(blocked, L"   ", &canonical) == MuteAppStatus::InvalidAppId);
    CHECK(addMutedAppId(blocked, L"Bad\x01App", &canonical) == MuteAppStatus::InvalidAppId);
    CHECK(addMutedAppId(blocked, L"DingTalk", &canonical, 1) == MuteAppStatus::LimitReached);

    // 4. 权限恢复受控 URI 白名单校验
    island::launch_security::LaunchTargetPolicy settingsPolicy{};
    settingsPolicy.allowHttps = false;
    settingsPolicy.allowMailto = false;
    settingsPolicy.allowLocalPath = false;
    settingsPolicy.allowControlledMsSettings = true;

    CHECK(island::launch_security::ValidateLaunchTarget(
              std::wstring_view(L"ms-settings:privacy-notifications"), settingsPolicy).ok);
    CHECK(island::launch_security::ValidateLaunchTarget(
              std::wstring_view(L"ms-settings:notifications"), settingsPolicy).ok);
    CHECK(!island::launch_security::ValidateLaunchTarget(
              std::wstring_view(L"ms-settings:developers"), settingsPolicy).ok);
    CHECK(!island::launch_security::ValidateLaunchTarget(
              std::wstring_view(L"javascript:alert(1)"), settingsPolicy).ok);
    CHECK(!island::launch_security::ValidateLaunchTarget(
              std::wstring_view(L"\\\\evil\\share\\a.exe"), settingsPolicy).ok);

    island::launch_security::LaunchTargetPolicy strictPolicy{};
    strictPolicy.allowControlledMsSettings = false;
    CHECK(!island::launch_security::ValidateLaunchTarget(
              std::wstring_view(L"ms-settings:privacy-notifications"), strictPolicy).ok);
}

void testAudioOutputDispatcherCore() {
    using namespace island::audio_output;

    // 1. 设备 ID 校验
    std::string errCode, errMsg;
    CHECK(validateAudioDeviceId("{0.0.0.00000000}.{11111111-2222-3333-4444-555555555555}", &errCode, &errMsg));
    CHECK(!validateAudioDeviceId("", &errCode, &errMsg) && errCode == "EMPTY_DEVICE_ID");
    CHECK(!validateAudioDeviceId(" {abc}", &errCode, &errMsg) && errCode == "INVALID_DEVICE_ID");
    CHECK(!validateAudioDeviceId("abc\n", &errCode, &errMsg) && errCode == "INVALID_DEVICE_ID");
    CHECK(!validateAudioDeviceId(std::string(513, 'x'), &errCode, &errMsg) && errCode == "INVALID_DEVICE_ID");

    // 2. 正常查询与切换
    std::string activeDefault = "{0.0.0.00000000}.{dev-1}";
    bool failSwitch = false;
    AudioOutputBackendAdapter adapter{};
    adapter.enumerateRenderDevices = [&]() {
        AudioOutputListResult r{};
        r.ok = true;
        AudioOutputDevice d1{};
        d1.id = "{0.0.0.00000000}.{dev-1}";
        d1.name = "Speakers (Realtek)";
        d1.formFactor = "speakers";
        d1.isDefaultConsole = (activeDefault == d1.id);
        d1.isDefaultMultimedia = (activeDefault == d1.id);
        d1.isDefaultCommunications = (activeDefault == d1.id);
        AudioOutputDevice d2{};
        d2.id = "{0.0.0.00000000}.{dev-2}";
        d2.name = "Headphones (USB-C)";
        d2.formFactor = "headphones";
        d2.isDefaultConsole = (activeDefault == d2.id);
        d2.isDefaultMultimedia = (activeDefault == d2.id);
        d2.isDefaultCommunications = (activeDefault == d2.id);
        r.devices = {d1, d2};
        return r;
    };
    adapter.applyDefaultEndpoint = [&](std::string_view id) {
        AudioOutputSwitchResult sw{};
        sw.deviceId = std::string(id);
        if (failSwitch) {
            sw.ok = false;
            sw.policyInterface = "IPolicyConfig";
            sw.errorCode = "SET_DEFAULT_FAILED";
            sw.hresult = static_cast<int32_t>(0x80070005);
            sw.messageZh = "拒绝访问";
            return sw;
        }
        activeDefault = std::string(id);
        sw.ok = true;
        sw.policyInterface = "IPolicyConfig";
        sw.hresult = 0;
        return sw;
    };

    AudioOutputDispatcher dispatcher(adapter);
    const auto list1 = dispatcher.listDevices();
    CHECK(list1.ok);
    CHECK(list1.devices.size() == 2);
    CHECK(list1.defaultDeviceId == "{0.0.0.00000000}.{dev-1}");

    const auto swOk = dispatcher.setDefaultDevice("{0.0.0.00000000}.{dev-2}");
    CHECK(swOk.ok);
    CHECK(swOk.policyInterface == "IPolicyConfig");
    CHECK(swOk.deviceName == "Headphones (USB-C)");
    CHECK(dispatcher.listDevices().defaultDeviceId == "{0.0.0.00000000}.{dev-2}");

    // 3. 不存在的设备必须明确返回 DEVICE_NOT_FOUND
    const auto swMissing = dispatcher.setDefaultDevice("{0.0.0.00000000}.{missing}");
    CHECK(!swMissing.ok);
    CHECK(swMissing.errorCode == "DEVICE_NOT_FOUND");

    // 4. COM 切换失败必须明确透传错误码与 HRESULT（严禁静默假成功）
    failSwitch = true;
    const auto swErr = dispatcher.setDefaultDevice("{0.0.0.00000000}.{dev-1}");
    CHECK(!swErr.ok);
    CHECK(swErr.errorCode == "SET_DEFAULT_FAILED");
    CHECK(swErr.hresult == static_cast<int32_t>(0x80070005));
}

void testVolumeNoticeCardActionBinding() {
    using namespace island::usb_system;

    // 1. 合法移动磁盘盘符解析（来自 card.id 或 card.detail）
    CHECK(parseVolumeNoticeDriveLetter(L"volume:E:\\", L"Backup (E:\\)") == 'E');
    CHECK(parseVolumeNoticeDriveLetter(L"volume", L"MyUSB (f:\\)") == 'F');
    CHECK(parseVolumeNoticeDriveLetter(L"volume:g:", L"") == 'G');

    // 2. 恶意/畸形输入拒绝
    CHECK(!parseVolumeNoticeDriveLetter(L"volume:..\\E", L"").has_value());
    CHECK(!parseVolumeNoticeDriveLetter(L"volume:\\\\server\\share", L"").has_value());
    CHECK(!parseVolumeNoticeDriveLetter(L"volume:E:\\sub", L"").has_value());
    CHECK(!parseVolumeNoticeDriveLetter(L"volume", L"设备状态").has_value());

    // 3. 动作绑定规则：已连接非系统盘允许打开与安全弹出；系统盘 C: 严禁弹出；断开状态两者均禁止
    const auto usbOk = resolveVolumeNoticeActions(true, true, L"volume:E:\\", L"MyUSB (E:\\)");
    CHECK(usbOk.canOpen && usbOk.canEject && usbOk.driveRoot == L"E:\\");

    const auto sysDisk = resolveVolumeNoticeActions(true, true, L"volume:C:\\", L"Windows (C:\\)");
    CHECK(sysDisk.canOpen && !sysDisk.canEject);

    const auto disconnected = resolveVolumeNoticeActions(true, false, L"volume:E:\\", L"MyUSB (E:\\)");
    CHECK(!disconnected.canOpen && !disconnected.canEject);

    const auto notVolume = resolveVolumeNoticeActions(false, true, L"volume:E:\\", L"MyUSB (E:\\)");
    CHECK(!notVolume.canOpen && !notVolume.canEject);

    // 4. UIA 语义树验证：已连接移动磁盘暴露打开 + 安全弹出节点
    island::Activity volCard;
    volCard.card = island::Card::notice;
    volCard.device = island::DeviceKind::volume;
    volCard.id = L"volume:E:\\";
    volCard.title = L"移动磁盘";
    volCard.detail = L"MyUSB (E:\\)";
    volCard.value = L"已连接";
    volCard.running = true;
    volCard.primary = L"usbOpen";
    volCard.auxiliary = L"usbEject";

    island::accessibility::IslandAccessibilitySnapshot snap{};
    snap.activity = std::make_shared<island::Activity>(volCard);
    snap.visible = true;
    snap.frameWidthDip = 292.f;
    snap.frameHeightDip = 52.f;
    const auto tree = island::accessibility::buildSemanticTree(snap);
    const auto* openNode = tree.findByAutomationId(L"dotisle.notice.activate");
    const auto* ejectNode = tree.findByAutomationId(L"dotisle.notice.eject");
    CHECK(openNode != nullptr && openNode->name == L"打开移动磁盘 E:\\" && openNode->actionParam == L"E:\\");
    CHECK(ejectNode != nullptr && ejectNode->name == L"安全弹出移动磁盘 E:\\" &&
          ejectNode->actionKind == island::accessibility::NodeActionKind::NoticeEject &&
          ejectNode->actionParam == L"E:\\");

    // 断开连接时不暴露安全弹出节点
    volCard.running = false;
    volCard.value = L"已断开";
    snap.activity = std::make_shared<island::Activity>(volCard);
    const auto discTree = island::accessibility::buildSemanticTree(snap);
    CHECK(discTree.findByAutomationId(L"dotisle.notice.eject") == nullptr);
}

void testCalendarMeetingUrlDomainPriority() {
    using namespace island::calendar;

    // 1. 域名优先级顺序：Teams > Zoom > Google Meet > 腾讯会议 > 飞书/Lark > 钉钉 > Webex > 普通回退 > 文档链接
    CHECK(meetingUrlDomainPriority("https://teams.microsoft.com/l/meetup-join/19%3ameeting") >
          meetingUrlDomainPriority("https://us02web.zoom.us/j/88812345678"));
    CHECK(meetingUrlDomainPriority("https://us02web.zoom.us/j/88812345678") >
          meetingUrlDomainPriority("https://meet.google.com/abc-defg-hij"));
    CHECK(meetingUrlDomainPriority("https://meet.google.com/abc-defg-hij") >
          meetingUrlDomainPriority("https://meeting.tencent.com/dm/abc12345"));
    CHECK(meetingUrlDomainPriority("https://meeting.tencent.com/dm/abc12345") >
          meetingUrlDomainPriority("https://vc.feishu.cn/j/123456789"));
    CHECK(meetingUrlDomainPriority("https://vc.feishu.cn/j/123456789") >
          meetingUrlDomainPriority("https://meeting.dingtalk.com/j/987654321"));
    CHECK(meetingUrlDomainPriority("https://meeting.dingtalk.com/j/987654321") >
          meetingUrlDomainPriority("https://acme.webex.com/meet/alice"));
    CHECK(meetingUrlDomainPriority("https://acme.webex.com/meet/alice") >
          meetingUrlDomainPriority("https://meet.example.com/room-42"));
    CHECK(meetingUrlDomainPriority("https://meet.example.com/room-42") >
          meetingUrlDomainPriority("https://docs.google.com/document/d/12345"));

    // 2. 描述中包含多个无关网页/文档链接时，精准提取真实会议链接（不被首个文档链接抢占）
    const std::string descWithNoise =
        "议程文档：https://docs.google.com/document/d/agenda-2026\n"
        "项目维基：https://wiki.example.com/q4/review\n"
        "请点击入会：https://us02web.zoom.us/j/88812345678?pwd=xyz。谢谢！";
    CHECK(extractMeetingUrl(descWithNoise) == "https://us02web.zoom.us/j/88812345678?pwd=xyz");

    // 3. 同一事件中含多个主流会议链接时按优先级挑选（Teams 优于 腾讯会议）
    const std::string multiProviders =
        "备用腾讯会议：https://meeting.tencent.com/dm/backup123）\n"
        "主会场 Teams：HTTPS://teams.microsoft.com/l/meetup-join/main999，请准时参加。";
    CHECK(extractMeetingUrl(multiProviders) == "https://teams.microsoft.com/l/meetup-join/main999");

    // 4. 跨字段 selectBestMeetingUrl：URL 字段为无关文档链接时，仍能命中 DESCRIPTION 中的真实飞书会议链接
    CHECK(selectBestMeetingUrl(
              "https://notion.so/team/meeting-notes",
              "3F 会议室",
              "飞书视频会议：https://vc.feishu.cn/j/556677889") == "https://vc.feishu.cn/j/556677889");

    // 5. 无主流会议域名时，平滑兼容普通合法 HTTPS 回退链接
    CHECK(selectBestMeetingUrl("", "https://meet.example.com/room-42", "") ==
          "https://meet.example.com/room-42");

    // 6. 边界与畸形/SSRF 输入：拒绝 http://、内网 IP、localhost、空输入
    CHECK(extractMeetingUrl("http://zoom.us/j/123456").empty());
    CHECK(extractMeetingUrl("https://127.0.0.1/meet/room").empty());
    CHECK(extractMeetingUrl("https://localhost/teams").empty());
    CHECK(extractMeetingUrl("https://192.168.1.10/vc/123").empty());
    CHECK(extractMeetingUrl("").empty());

    // 7. ICS 端到端解析验证
    const std::string ics =
        "BEGIN:VCALENDAR\r\n"
        "VERSION:2.0\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:prio-test-1\r\n"
        "DTSTART:20261226T100000Z\r\n"
        "DTEND:20261226T110000Z\r\n"
        "SUMMARY:架构评审\r\n"
        "URL:https://docs.google.com/document/d/design-doc\r\n"
        "DESCRIPTION:设计文档 https://github.com/org/repo/pull/1 \\n 腾讯会议 https://meeting.tencent.com/dm/arch2026\r\n"
        "END:VEVENT\r\n"
        "END:VCALENDAR\r\n";
    const auto events = parseIcsEvents(ics, "src-1", "测试日历", 1798200000LL, 1798400000LL);
    CHECK(events.size() == 1);
    if (!events.empty()) {
        CHECK(events.front().meetingUrl == "https://meeting.tencent.com/dm/arch2026");
    }
}

}  // namespace

int main() {
    testVerificationCodeDequeueAndUiaChain();
    testRegistryFilterMuteListAndPermissionWhitelist();
    testAudioOutputDispatcherCore();
    testVolumeNoticeCardActionBinding();
    testCalendarMeetingUrlDomainPriority();

    if (g_failures != 0) {
        std::fprintf(stderr, "p1_p2_notif_audio_usb_calendar_test FAILED: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("p1_p2_notif_audio_usb_calendar_test PASSED\n");
    return 0;
}
