// 跨平台 C++23 单元测试：覆盖 P2 批次 D 核心纯逻辑
// 1. 开机自启注册表快照解析与防漂移对账（autostart_sync.h）
// 2. 单实例重复启动激活事件命名与状态机（single_instance_core.h）
// 3. 首启免责声明中/英文 i18n 文案与章节标题识别（consent_i18n.h）

#include "autostart_sync.h"
#include "consent_i18n.h"
#include "single_instance_core.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int g_failed = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        ++g_failed;
    }
}

void testAutostartCommandParsing() {
    using namespace island::autostart_sync;

    check(extractExecutableFromRunCommand("\"C:\\Users\\Demo\\AppData\\Local\\Programs\\DotIsle\\LyricIsland.exe\"") ==
              "C:\\Users\\Demo\\AppData\\Local\\Programs\\DotIsle\\LyricIsland.exe",
          "quoted executable path");
    check(extractExecutableFromRunCommand("\"C:\\Program Files\\DotIsle\\LyricIsland.exe\" --minimized") ==
              "C:\\Program Files\\DotIsle\\LyricIsland.exe",
          "quoted path with args");
    check(extractExecutableFromRunCommand("C:\\DotIsle\\LyricIsland.exe --demo") ==
              "C:\\DotIsle\\LyricIsland.exe",
          "unquoted path with args");
    check(extractExecutableFromRunCommand("C:\\Program Files\\DotIsle\\LyricIsland.exe") ==
              "C:\\Program Files\\DotIsle\\LyricIsland.exe",
          "unquoted path with spaces ending in .exe");
    check(extractExecutableFromRunCommand("   ").empty(), "whitespace-only command returns empty");
    check(extractExecutableFromRunCommand("\"C:\\unclosed\\LyricIsland.exe").empty(),
          "unclosed quote returns empty");

    check(normalizeWindowsPath("C:/Users/Demo//DotIsle\\LyricIsland.EXE") ==
              normalizeWindowsPath("c:\\users\\demo\\dotisle\\lyricisland.exe"),
          "windows path normalization is case and slash insensitive");
}

void testAutostartReconciliation() {
    using namespace island::autostart_sync;

    const std::string exe = "C:\\Users\\Alice\\AppData\\Local\\Programs\\DotIsle\\LyricIsland.exe";

    // 1) 配置开启，但注册表 Run 项已被外部删除 -> 检测漂移并纠正为 false
    {
        AutoStartRegistrySnapshot snap{};
        snap.hasRunValue = false;
        const auto res = reconcileAutoStartState(true, snap, exe, false);
        check(!res.effectiveEnabled, "deleted run entry -> effectiveEnabled false");
        check(res.drifted, "deleted run entry -> drifted true");
        check(res.shouldPersistConfig, "deleted run entry -> shouldPersistConfig true");
    }

    // 2) 配置开启，Run 项存在，但被任务管理器在 StartupApproved\Run 中禁用（0x03）-> 检测漂移并纠正为 false
    {
        AutoStartRegistrySnapshot snap{};
        snap.hasRunValue = true;
        snap.runCommand = "\"" + exe + "\"";
        snap.hasStartupApproved = true;
        snap.startupApprovedBytes = {0x03, 0x00, 0x00, 0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80};
        const auto res = reconcileAutoStartState(true, snap, exe, false);
        check(!res.effectiveEnabled, "task manager disabled (0x03) -> effectiveEnabled false");
        check(res.disabledByStartupApproved, "task manager disabled flag set");
        check(res.drifted, "task manager disabled -> drifted true");
        check(res.shouldPersistConfig, "task manager disabled -> shouldPersistConfig true");
    }

    // 3) StartupApproved 显式启用（0x02 / 0x06）且路径一致 -> 保持开启且无漂移
    {
        AutoStartRegistrySnapshot snap{};
        snap.hasRunValue = true;
        snap.runCommand = "\"" + exe + "\"";
        snap.hasStartupApproved = true;
        snap.startupApprovedBytes = {0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
        const auto res = reconcileAutoStartState(true, snap, exe, false);
        check(res.effectiveEnabled, "approved 0x02 -> effectiveEnabled true");
        check(!res.drifted, "approved 0x02 matching config -> no drift");
        check(!res.shouldPersistConfig, "no drift -> no persist");
    }

    // 4) 安装向导勾选了开机自启但 settings.json 仍为默认 false -> 回读同步为 true
    {
        AutoStartRegistrySnapshot snap{};
        snap.hasRunValue = true;
        snap.runCommand = "\"" + exe + "\"";
        const auto res = reconcileAutoStartState(false, snap, exe, false);
        check(res.effectiveEnabled, "installer-enabled run key -> effectiveEnabled true");
        check(res.drifted, "installer-enabled run key -> drifted true");
        check(res.shouldPersistConfig, "installer-enabled run key -> shouldPersistConfig true");
    }

    // 5) Run 项指向其他目录旧版可执行文件 -> 判定不匹配，避免假开启
    {
        AutoStartRegistrySnapshot snap{};
        snap.hasRunValue = true;
        snap.runCommand = "\"D:\\OldDotIsle\\LyricIsland.exe\"";
        const auto res = reconcileAutoStartState(true, snap, exe, false);
        check(!res.effectiveEnabled, "mismatched exe path -> effectiveEnabled false");
        check(res.pointsToDifferentExecutable, "mismatched exe path flag set");
        check(res.drifted, "mismatched exe path -> drifted true");
    }

    // 6) State C 损坏配置只读态下：允许内存纠偏，但严禁覆写损坏的 settings.json
    {
        AutoStartRegistrySnapshot snap{};
        snap.hasRunValue = false;
        const auto res = reconcileAutoStartState(true, snap, exe, true);
        check(!res.effectiveEnabled, "readonly config -> effectiveEnabled false");
        check(res.drifted, "readonly config -> drifted true");
        check(!res.shouldPersistConfig, "readonly config -> must not persist");
    }
}

void testSingleInstanceActivation() {
    using namespace island::single_instance;

    check(buildActivateEventName("LyricIsland.Native.Settings.v1") ==
              "Local\\DotIsle.Activate.LyricIsland.Native.Settings.v1",
          "production activate event name");
    check(buildActivateAckEventName("LyricIsland.Native.Settings.v1") ==
              "Local\\DotIsle.Activated.LyricIsland.Native.Settings.v1",
          "production activate ack event name");
    check(buildActivateEventName("a/b:c\\d") == "Local\\DotIsle.Activate.a_b_c_d",
          "event name sanitizes invalid characters");

    // 首次启动持有互斥锁 -> PrimaryAcquired，不触发任何唤醒回调
    {
        bool eventCalled = false;
        bool pipeCalled = false;
        DuplicateOps ops{};
        ops.signalNamedEventAndAwait = [&]() { eventCalled = true; return true; };
        ops.signalPipeFallback = [&]() { pipeCalled = true; return true; };
        const auto action = resolveDuplicateInstance(false, ops);
        check(action == DuplicateAction::PrimaryAcquired, "primary instance acquired");
        check(!eventCalled && !pipeCalled, "primary does not call wake ops");
    }

    // 重复启动且命名事件确认成功 -> ActivatedExisting，不触发管道回退
    {
        bool eventCalled = false;
        bool pipeCalled = false;
        DuplicateOps ops{};
        ops.signalNamedEventAndAwait = [&]() { eventCalled = true; return true; };
        ops.signalPipeFallback = [&]() { pipeCalled = true; return true; };
        const auto action = resolveDuplicateInstance(true, ops);
        check(action == DuplicateAction::ActivatedExisting, "named event activates existing");
        check(eventCalled && !pipeCalled, "pipe fallback skipped when event ack succeeds");
    }

    // 命名事件失败时自动走管道回退 -> ActivatedExisting
    {
        bool eventCalled = false;
        bool pipeCalled = false;
        DuplicateOps ops{};
        ops.signalNamedEventAndAwait = [&]() { eventCalled = true; return false; };
        ops.signalPipeFallback = [&]() { pipeCalled = true; return true; };
        const auto action = resolveDuplicateInstance(true, ops);
        check(action == DuplicateAction::ActivatedExisting, "pipe fallback activates existing");
        check(eventCalled && pipeCalled, "both paths attempted in order");
    }

    // 双路径均失败 -> ActivationFailed
    {
        DuplicateOps ops{};
        ops.signalNamedEventAndAwait = []() { return false; };
        ops.signalPipeFallback = []() { return false; };
        const auto action = resolveDuplicateInstance(true, ops);
        check(action == DuplicateAction::ActivationFailed, "both paths failed -> ActivationFailed");
    }

    // 管道回退 v1 载荷与严格响应校验
    {
        const auto payload = buildPipeFallbackSettingsPayload();
        check(payload == "{\"version\":1,\"command\":\"settings\"}\n", "v1 pipe fallback payload matches server contract");
        check(isPipeFallbackSuccessResponse("{\"success\":true}\n"), "valid success:true line accepted");
        check(isPipeFallbackSuccessResponse("  {\"success\": true, \"message\": \"ok\"} \r\n"), "valid success:true with whitespace accepted");
        check(!isPipeFallbackSuccessResponse("{\"success\":false,\"error\":\"invalid v1 request\"}\n"), "invalid v1 request rejected");
        check(!isPipeFallbackSuccessResponse("{\"success\":\"true\"}\n"), "string true rejected");
        check(!isPipeFallbackSuccessResponse("{\"message\":\"ok\"}\n"), "missing success rejected");
        check(!isPipeFallbackSuccessResponse("{\"success\":true"), "truncated JSON rejected");
        check(!isPipeFallbackSuccessResponse(""), "empty response rejected");
        check(!isPipeFallbackSuccessResponse("not-json"), "malformed JSON rejected");
    }
}

void testConsentI18n() {
    using namespace island::consent_i18n;

    check(normalizeConsentLocale("en") == "en-US", "en -> en-US");
    check(normalizeConsentLocale("en_GB") == "en-US", "en_GB -> en-US");
    check(normalizeConsentLocale("zh-CN") == "zh-CN", "zh-CN -> zh-CN");
    check(normalizeConsentLocale("") == "zh-CN", "empty -> zh-CN");

    check(resolveConsentLocale("en-US", "zh-CN") == "en-US", "settings language overrides system");
    check(resolveConsentLocale("", "en-GB") == "en-US", "fallback to system language");
    check(resolveConsentLocale("", "") == "zh-CN", "default fallback zh-CN");

    const auto zh = copyForLocale("zh-CN");
    check(zh.locale == "zh-CN" && zh.disclaimerResourceId == 102, "zh-CN copy resource 102");
    check(zh.acceptButton == "同意并继续" && zh.declineButton == "不同意并退出", "zh-CN buttons");

    const auto en = copyForLocale("en-US");
    check(en.locale == "en-US" && en.disclaimerResourceId == 105, "en-US copy resource 105");
    check(en.acceptButton == "Agree & Continue" && en.declineButton == "Decline & Exit", "en-US buttons");
    check(en.windowTitle != zh.windowTitle && en.subtitle != zh.subtitle, "en-US localized strings distinct");

    check(isSectionHeadingLine("一、软件性质与用途"), "Chinese section heading detected");
    check(isSectionHeadingLine("7. Reading, Consent, and Exit"), "English section heading detected");
    check(!isSectionHeadingLine("Normal body paragraph."), "Body text not treated as section heading");
}

} // namespace

int main() {
    testAutostartCommandParsing();
    testAutostartReconciliation();
    testSingleInstanceActivation();
    testConsentI18n();
    if (g_failed != 0) {
        std::fprintf(stderr, "p2_installer_autostart_single_instance_test: %d checks failed\n", g_failed);
        return 1;
    }
    std::printf("p2_installer_autostart_single_instance_test: all checks passed\n");
    return 0;
}
