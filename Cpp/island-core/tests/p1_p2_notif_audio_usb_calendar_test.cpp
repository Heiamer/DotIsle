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
    CHECK(extractVerificationCodeCore(L"Your passcode is 619042") == L"619042");
    CHECK(extractVerificationCodeCore(L"482910 is your GitHub verification code. Valid for 10 minutes.") == L"482910");
    CHECK(extractVerificationCodeCore(L"今天 10:30 开产品评审会，会议室 302") == L"");
    CHECK(extractVerificationCodeCore(L"您的验证码 123 太短无效") == L"");
    CHECK(extractVerificationCodeCore(L"") == L"");

    // 1b. 严格 ASCII 词边界负向测试：禁止英文子串误触发（shipping/shopping/vscode/hotspot/potpie）
    CHECK(extractVerificationCodeCore(L"Your shipping order 20261226 has arrived") == L"");
    CHECK(extractVerificationCodeCore(L"Weekend shopping deals up to 5000 points") == L"");
    CHECK(extractVerificationCodeCore(L"VSCode 1.96.2026 update ready, build 884210") == L"");
    CHECK(extractVerificationCodeCore(L"Personal hotspot connected: port 8080") == L"");
    CHECK(extractVerificationCodeCore(L"Fresh potpie order #991234 is ready") == L"");
    CHECK(!containsAsciiWordIgnoreCase(L"shipping", L"pin"));
    CHECK(!containsAsciiWordIgnoreCase(L"shopping", L"pin"));
    CHECK(!containsAsciiWordIgnoreCase(L"vscode", L"code"));
    CHECK(!containsAsciiWordIgnoreCase(L"potpie", L"otp"));
    CHECK(containsAsciiWordIgnoreCase(L"Your PIN: 4829", L"pin"));
    CHECK(containsAsciiWordIgnoreCase(L"您的code是123456", L"code"));

    // 1c. 真实银行短信与多数字混合短信：排除年份、银行卡尾号、金额与客服/通道号，精准取提示词邻近验证码
    CHECK(extractVerificationCodeCore(
              L"【招商银行】您尾号1234的储蓄卡于2026年12月26日申请快捷支付，验证码为 839201，5分钟内有效，如有疑问请致电95555。") == L"839201");
    CHECK(extractVerificationCodeCore(
              L"2026-12-26 【建设银行】尾号6789账户动态验证码：504912（通道号10698000）") == L"504912");
    CHECK(extractVerificationCodeCore(
              L"【工商银行】2026/12/26 尾号8812支出¥1280，如确认交易请输入校验码 947302，客服热线95588") == L"947302");
    CHECK(extractVerificationCodeCore(
              L"Your card ending in 4321 was charged $2500 on 2026-12-26. Enter OTP: 771905. Support: 80012345.") == L"771905");
    // 仅有银行卡尾号、年份、金额、客服号而无真实验证码时，必须返回空字符串
    CHECK(extractVerificationCodeCore(
              L"【中国银行】您尾号4321的账户2026/12/26消费1280元，如非本人操作请致电95566，本次交易无需验证码。") == L"");
    CHECK(extractVerificationCodeCore(
              L"您的验证码已过期，请重新获取。订单号12345678，客服热线95588") == L"");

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

    // 非 C: 真实系统盘/安装盘上下文保护：Windows 装在 D:、应用装在 F: 时均禁止弹出
    SystemDriveContext customSysCtx{};
    customSysCtx.systemDrive = 'D';
    customSysCtx.windowsDrive = 'D';
    customSysCtx.bootDrive = 'G';
    customSysCtx.appDrive = 'F';
    CHECK(resolveVolumeNoticeActions(true, true, L"volume:D:\\", L"System (D:\\)", customSysCtx).canOpen);
    CHECK(!resolveVolumeNoticeActions(true, true, L"volume:D:\\", L"System (D:\\)", customSysCtx).canEject);
    CHECK(!resolveVolumeNoticeActions(true, true, L"volume:F:\\", L"AppDisk (F:\\)", customSysCtx).canEject);
    CHECK(!resolveVolumeNoticeActions(true, true, L"volume:G:\\", L"BootDisk (G:\\)", customSysCtx).canEject);
    CHECK(resolveVolumeNoticeActions(true, true, L"volume:E:\\", L"MyUSB (E:\\)", customSysCtx).canEject);

    const auto disconnected = resolveVolumeNoticeActions(true, false, L"volume:E:\\", L"MyUSB (E:\\)");
    CHECK(!disconnected.canOpen && !disconnected.canEject);

    const auto notVolume = resolveVolumeNoticeActions(false, true, L"volume:E:\\", L"MyUSB (E:\\)");
    CHECK(!notVolume.canOpen && !notVolume.canEject);

    // 4. 单一事实来源几何热区与 UIA 边界 100% 一致、零重叠且最右侧 54 DIP 严格为关闭按钮
    {
        using namespace island::accessibility;
        auto rectsOverlap = [](const RectD& a, const RectD& b) {
            if (a.empty() || b.empty()) return false;
            return a.left < b.left + b.width && b.left < a.left + a.width &&
                   a.top < b.top + b.height && b.top < a.top + a.height;
        };

        // 4a. 常规宽度（292 x 52）带弹出按钮：primary=[0,184), eject=[184,238), dismiss=[238,292)
        const auto zones = computeNoticeHotzones(292.f, 52.f, true);
        CHECK(zones.primary.left == 0.f && zones.primary.width == 184.f);
        CHECK(zones.eject.left == 184.f && zones.eject.width == 54.f);
        CHECK(zones.dismiss.left == 238.f && zones.dismiss.width == 54.f);
        CHECK(hitTestNoticeHotzones(zones, 10.f, 26.f) == NoticeHitZone::Primary);
        CHECK(hitTestNoticeHotzones(zones, 183.5f, 26.f) == NoticeHitZone::Primary);
        CHECK(hitTestNoticeHotzones(zones, 184.f, 26.f) == NoticeHitZone::Eject);
        CHECK(hitTestNoticeHotzones(zones, 237.5f, 26.f) == NoticeHitZone::Eject);
        // 最右侧 54 DIP 严格为 Dismiss，绝不误触发 Eject
        CHECK(hitTestNoticeHotzones(zones, 238.f, 26.f) == NoticeHitZone::Dismiss);
        CHECK(hitTestNoticeHotzones(zones, 291.5f, 26.f) == NoticeHitZone::Dismiss);

        // 4b. 窄宽度边界（90 DIP 与 40 DIP）：零重叠且最右侧优先保障关闭按钮
        const auto narrow90 = computeNoticeHotzones(90.f, 44.f, true);
        CHECK(narrow90.primary.width == 0.f);
        CHECK(narrow90.eject.left == 0.f && narrow90.eject.width == 36.f);
        CHECK(narrow90.dismiss.left == 36.f && narrow90.dismiss.width == 54.f);
        CHECK(hitTestNoticeHotzones(narrow90, 35.5f, 20.f) == NoticeHitZone::Eject);
        CHECK(hitTestNoticeHotzones(narrow90, 36.f, 20.f) == NoticeHitZone::Dismiss);

        const auto narrow40 = computeNoticeHotzones(40.f, 44.f, true);
        CHECK(narrow40.primary.width == 0.f && narrow40.eject.width == 0.f);
        CHECK(narrow40.dismiss.left == 0.f && narrow40.dismiss.width == 40.f);
        CHECK(hitTestNoticeHotzones(narrow40, 20.f, 20.f) == NoticeHitZone::Dismiss);

        // 4c. UIA 语义树验证：已连接移动磁盘暴露打开 + 安全弹出 + 关闭三个零重叠节点，且与 computeNoticeHotzones 100% 对齐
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

        IslandAccessibilitySnapshot snap{};
        snap.activity = std::make_shared<island::Activity>(volCard);
        snap.visible = true;
        snap.frameWidthDip = 292.f;
        snap.frameHeightDip = 52.f;
        snap.systemDriveContext = customSysCtx;
        const auto tree = buildSemanticTree(snap);
        const auto* openNode = tree.findByAutomationId(L"dotisle.notice.activate");
        const auto* ejectNode = tree.findByAutomationId(L"dotisle.notice.eject");
        const auto* dismissNode = tree.findByAutomationId(L"dotisle.notice.dismiss");
        CHECK(openNode != nullptr && openNode->name == L"打开移动磁盘 E:\\" && openNode->actionParam == L"E:\\");
        CHECK(ejectNode != nullptr && ejectNode->name == L"安全弹出移动磁盘 E:\\" &&
              ejectNode->actionKind == NodeActionKind::NoticeEject &&
              ejectNode->actionParam == L"E:\\");
        CHECK(dismissNode != nullptr && dismissNode->actionKind == NodeActionKind::NoticeDismiss);
        if (openNode && ejectNode && dismissNode) {
            CHECK(!rectsOverlap(openNode->bounds, ejectNode->bounds));
            CHECK(!rectsOverlap(openNode->bounds, dismissNode->bounds));
            CHECK(!rectsOverlap(ejectNode->bounds, dismissNode->bounds));
            CHECK(openNode->bounds.left + openNode->bounds.width == ejectNode->bounds.left);
            CHECK(ejectNode->bounds.left + ejectNode->bounds.width == dismissNode->bounds.left);
            CHECK(openNode->bounds.width == 184.0);
            CHECK(ejectNode->bounds.width == 54.0);
            CHECK(dismissNode->bounds.width == 54.0);
        }

        // 受保护的安装盘 F: 不暴露安全弹出 UIA 节点
        volCard.id = L"volume:F:\\";
        volCard.detail = L"AppDisk (F:\\)";
        snap.activity = std::make_shared<island::Activity>(volCard);
        const auto protectedTree = buildSemanticTree(snap);
        CHECK(protectedTree.findByAutomationId(L"dotisle.notice.eject") == nullptr);

        // 断开连接时不暴露安全弹出节点
        volCard.id = L"volume:E:\\";
        volCard.detail = L"MyUSB (E:\\)";
        volCard.running = false;
        volCard.value = L"已断开";
        snap.activity = std::make_shared<island::Activity>(volCard);
        const auto discTree = buildSemanticTree(snap);
        CHECK(discTree.findByAutomationId(L"dotisle.notice.eject") == nullptr);
    }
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

    // 6. 边界与畸形/SSRF 输入：拒绝 http://、内网 IPv4、IPv6 SSRF、localhost、空输入
    CHECK(extractMeetingUrl("http://zoom.us/j/123456").empty());
    CHECK(extractMeetingUrl("https://127.0.0.1/meet/room").empty());
    CHECK(extractMeetingUrl("https://localhost/teams").empty());
    CHECK(extractMeetingUrl("https://192.168.1.10/vc/123").empty());
    CHECK(extractMeetingUrl("https://[::1]/meet/room").empty());
    CHECK(extractMeetingUrl("https://[::1]").empty());
    CHECK(extractMeetingUrl("https://[::ffff:127.0.0.1]/meet/room").empty());
    CHECK(extractMeetingUrl("https://[::ffff:127.0.0.1]").empty());
    CHECK(extractMeetingUrl("https://[fe80::1]/vc/123").empty());
    CHECK(extractMeetingUrl("").empty());

    // 6b. 子域名伪造安全负向测试：evil-zoom.us 与 zoom.us.evil.com 绝不可冒充 Zoom 域名优先级
    CHECK(meetingUrlDomainPriority("https://evil-zoom.us/j/12345678") <
          meetingUrlDomainPriority("https://us02web.zoom.us/j/12345678"));
    CHECK(meetingUrlDomainPriority("https://zoom.us.evil.com/j/12345678") <
          meetingUrlDomainPriority("https://us02web.zoom.us/j/12345678"));
    CHECK(meetingUrlDomainPriority("https://evil-zoom.us/j/12345678") == 10);
    CHECK(meetingUrlDomainPriority("https://zoom.us.evil.com/j/12345678") == 10);
    CHECK(extractMeetingUrl(
              "钓鱼链接 https://evil-zoom.us/j/999 备用 https://zoom.us.evil.com/j/888 "
              "真实会场 https://meet.google.com/abc-defg-hij") ==
          "https://meet.google.com/abc-defg-hij");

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

void testOtpClipboardRetryAndBranchIsolation() {
    using namespace island::notification_core;

    // 1. 首次即成功：仅尝试 1 次，零退避
    {
        uint32_t sleeps = 0;
        auto res = tryClipboardOperationWithRetry(
            []() { return true; },
            [&](uint32_t) { ++sleeps; });
        CHECK(res.succeeded);
        CHECK(res.attempts == 1);
        CHECK(res.totalBackoffMs == 0);
        CHECK(sleeps == 0);
    }

    // 2. 剪贴板短暂被占用：前 2 次失败、第 3 次成功
    {
        uint32_t callCount = 0;
        std::vector<uint32_t> backoffs;
        auto res = tryClipboardOperationWithRetry(
            [&]() {
                ++callCount;
                return callCount == 3;
            },
            [&](uint32_t ms) { backoffs.push_back(ms); },
            5, 15);
        CHECK(res.succeeded);
        CHECK(res.attempts == 3);
        CHECK(backoffs.size() == 2);
        CHECK(backoffs[0] == 15);
        CHECK(backoffs[1] == 30);
        CHECK(res.totalBackoffMs == 45);
    }

    // 3. 剪贴板持续占用：耗尽最大重试次数后返回失败
    {
        std::vector<uint32_t> backoffs;
        auto res = tryClipboardOperationWithRetry(
            []() { return false; },
            [&](uint32_t ms) { backoffs.push_back(ms); },
            5, 15);
        CHECK(!res.succeeded);
        CHECK(res.attempts == 5);
        CHECK(backoffs.size() == 4);
        CHECK(res.totalBackoffMs == 15 + 30 + 45 + 60);
    }

    // 4. 核心负向回归：OTP 复制失败时严禁穿透拉起来源应用，更严禁 dismissNotice 误删系统通知
    {
        const auto plan = resolveNoticePrimaryActivation(
            /*isOtp=*/true,
            /*isTestPipe=*/false,
            /*canOpenVolume=*/false,
            /*canOpenApp=*/true,
            /*otpCopySucceeded=*/false);
        CHECK(plan.action == NoticePrimaryActionKind::CopyOtp);
        CHECK(!plan.shouldOpenSourceApp);
        CHECK(!plan.shouldDismissNotice);
        CHECK(plan.shouldShowFeedback);
        CHECK(!plan.feedbackTitle.empty());
        CHECK(!plan.feedbackDetail.empty());
    }

    // 5. OTP 复制成功：关闭通知、不拉起应用、不弹错误提示
    {
        const auto plan = resolveNoticePrimaryActivation(true, false, false, true, true);
        CHECK(plan.action == NoticePrimaryActionKind::CopyOtp);
        CHECK(!plan.shouldOpenSourceApp);
        CHECK(plan.shouldDismissNotice);
        CHECK(!plan.shouldShowFeedback);
    }

    // 6. 测试管道模式下 OTP 不操作真实系统剪贴板但仍保持隔离分支
    {
        const auto plan = resolveNoticePrimaryActivation(true, true, false, true, false);
        CHECK(plan.action == NoticePrimaryActionKind::CopyOtp);
        CHECK(!plan.shouldOpenSourceApp);
        CHECK(plan.shouldDismissNotice);
        CHECK(!plan.shouldShowFeedback);
    }

    // 7. 普通移动磁盘提醒：走 OpenVolume 且交由后端结果决定关闭或展示失败反馈
    {
        const auto plan = resolveNoticePrimaryActivation(false, false, true, true, false);
        CHECK(plan.action == NoticePrimaryActionKind::OpenVolume);
        CHECK(!plan.shouldOpenSourceApp);
        CHECK(!plan.shouldDismissNotice);
    }

    // 8. 普通应用通知：允许拉起来源应用并关闭通知
    {
        const auto plan = resolveNoticePrimaryActivation(false, false, false, true, false);
        CHECK(plan.action == NoticePrimaryActionKind::ActivateApp);
        CHECK(plan.shouldOpenSourceApp);
        CHECK(plan.shouldDismissNotice);
    }
}

void testUsbEventOutcomeErrorFeedback() {
    using namespace island::usb_system;

    // 1. 成功时不弹错误横幅
    {
        const auto ok = evaluateUsbEventOutcome(true, true, L"已安全弹出 E:\\", "", L"E:\\");
        CHECK(ok.succeeded);
        CHECK(!ok.shouldShowNotice);
    }

    // 2. usbEject 失败（response success=false）：如实透传中文失败原因与错误码
    {
        const auto fail = evaluateUsbEventOutcome(
            true, false, L"设备正在被其他程序占用，无法弹出", "VETO_DEVICE_BUSY", L"E:\\");
        CHECK(!fail.succeeded);
        CHECK(fail.shouldShowNotice);
        CHECK(fail.title == L"安全弹出失败");
        CHECK(fail.detail == L"设备正在被其他程序占用，无法弹出");
        CHECK(fail.errorCode == "VETO_DEVICE_BUSY");
        CHECK(fail.statusValue == L"操作失败");
    }

    // 3. usbOpen 失败且响应消息为空时构造中文兜底反馈（含盘符）
    {
        const auto fail = evaluateUsbEventOutcome(false, false, L"", "", L"F:\\");
        CHECK(!fail.succeeded);
        CHECK(fail.shouldShowNotice);
        CHECK(fail.title == L"打开移动磁盘失败");
        CHECK(fail.detail.find(L"F:\\") != std::wstring::npos);
        CHECK(fail.errorCode == "USB_OPEN_FAILED");
    }

    // 4. 异常捕获路径：绝不静默吞错，构造真实中文异常反馈与错误码
    {
        const auto ex = evaluateUsbEventOutcome(
            true, false, L"", "", L"E:\\", L"WinRT 调度异常");
        CHECK(!ex.succeeded);
        CHECK(ex.shouldShowNotice);
        CHECK(ex.title == L"安全弹出失败");
        CHECK(ex.detail.find(L"WinRT 调度异常") != std::wstring::npos);
        CHECK(ex.errorCode == "USB_ACTION_EXCEPTION");
    }
}

void testAudioOutputExternalDefaultChangeCacheInvalidation() {
    using namespace island::audio_output;

    // 1. EDataFlow 过滤：仅 eRender(0) 与 eAll(2) 失效输出缓存，忽略 eCapture(1)
    CHECK(shouldInvalidateAudioOutputCacheForDefaultChange(0));
    CHECK(!shouldInvalidateAudioOutputCacheForDefaultChange(1));
    CHECK(shouldInvalidateAudioOutputCacheForDefaultChange(2));

    // 2. 外部默认输出设备变更导致缓存失效并重新枚举
    std::string activeDefault = "{0.0.0.00000000}.{speakers-guid}";
    uint32_t enumCalls = 0;
    bool failNextEnum = false;
    bool triggerConcurrentInvalidation = false;

    AudioOutputSnapshotCache cache;

    AudioOutputBackendAdapter adapter{};
    adapter.enumerateRenderDevices = [&]() -> AudioOutputListResult {
        ++enumCalls;
        if (triggerConcurrentInvalidation) {
            triggerConcurrentInvalidation = false;
            cache.invalidate(AudioEndpointChangeKind::DefaultRenderDeviceChanged);
        }
        AudioOutputListResult lr{};
        if (failNextEnum) {
            lr.ok = false;
            lr.errorCode = "ENUM_ENDPOINTS_FAILED";
            lr.messageZh = "枚举失败";
            return lr;
        }
        lr.ok = true;
        AudioOutputDevice spk{};
        spk.id = "{0.0.0.00000000}.{speakers-guid}";
        spk.name = "扬声器";
        spk.isDefaultConsole = (activeDefault == spk.id);
        spk.isDefaultMultimedia = (activeDefault == spk.id);
        AudioOutputDevice hp{};
        hp.id = "{0.0.0.00000000}.{headphones-guid}";
        hp.name = "头戴式耳机";
        hp.isDefaultConsole = (activeDefault == hp.id);
        hp.isDefaultMultimedia = (activeDefault == hp.id);
        lr.devices = {spk, hp};
        return lr;
    };
    AudioOutputDispatcher dispatcher(adapter);

    // 首次读取：缓存未命中 -> 枚举并缓存扬声器
    CHECK(cache.isDirty());
    auto first = cache.getOrRefresh(dispatcher);
    CHECK(first.ok);
    CHECK(first.defaultDeviceId == "{0.0.0.00000000}.{speakers-guid}");
    CHECK(enumCalls == 1);
    CHECK(cache.hasValidCache());

    // 二次读取：命中缓存，不重复枚举
    auto second = cache.getOrRefresh(dispatcher);
    CHECK(second.ok);
    CHECK(second.defaultDeviceId == "{0.0.0.00000000}.{speakers-guid}");
    CHECK(enumCalls == 1);

    // 模拟用户在 Windows 任务栏音量面板切换默认输出为耳机，触发 IMMNotificationClient::OnDefaultDeviceChanged
    activeDefault = "{0.0.0.00000000}.{headphones-guid}";
    cache.invalidate(AudioEndpointChangeKind::DefaultRenderDeviceChanged);
    CHECK(cache.isDirty());
    CHECK(!cache.hasValidCache());
    CHECK(cache.cached() == nullptr);
    CHECK(cache.invalidationCount() == 1);
    CHECK(cache.lastInvalidationReason() == AudioEndpointChangeKind::DefaultRenderDeviceChanged);

    // 再次读取：缓存已失效 -> 强制重新枚举，立即返回新的默认设备（耳机）
    auto third = cache.getOrRefresh(dispatcher);
    CHECK(third.ok);
    CHECK(third.defaultDeviceId == "{0.0.0.00000000}.{headphones-guid}");
    CHECK(enumCalls == 2);
    CHECK(cache.hasValidCache());

    // 3. 并发 ABA 防护：若枚举过程中再次发生外部切换，dirty 必须保持为 true 不可被错清
    cache.invalidate(AudioEndpointChangeKind::DeviceStateChanged);
    triggerConcurrentInvalidation = true;
    auto duringRace = cache.getOrRefresh(dispatcher);
    CHECK(duringRace.ok);
    CHECK(enumCalls == 3);
    CHECK(cache.isDirty());
    CHECK(!cache.hasValidCache());

    // 下一次读取会重新刷新并收敛为干净缓存
    auto afterRace = cache.getOrRefresh(dispatcher);
    CHECK(afterRace.ok);
    CHECK(enumCalls == 4);
    CHECK(cache.hasValidCache());

    // 4. 失效后枚举失败时绝不回退返回陈旧缓存
    cache.invalidate(AudioEndpointChangeKind::DeviceRemoved);
    failNextEnum = true;
    auto failed = cache.getOrRefresh(dispatcher);
    CHECK(!failed.ok);
    CHECK(!cache.hasValidCache());
    CHECK(cache.cached() == nullptr);
}

}  // namespace

int main() {
    testVerificationCodeDequeueAndUiaChain();
    testRegistryFilterMuteListAndPermissionWhitelist();
    testAudioOutputDispatcherCore();
    testVolumeNoticeCardActionBinding();
    testCalendarMeetingUrlDomainPriority();
    testOtpClipboardRetryAndBranchIsolation();
    testUsbEventOutcomeErrorFeedback();
    testAudioOutputExternalDefaultChangeCacheInvalidation();

    if (g_failures != 0) {
        std::fprintf(stderr, "p1_p2_notif_audio_usb_calendar_test FAILED: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("p1_p2_notif_audio_usb_calendar_test PASSED\n");
    return 0;
}
