#include "audio_output_core.h"
#include "battery_alert_core.h"
#include "bluetooth_device_core.h"
#include "calendar_sync.h"
#include "clipboard_core.h"
#include "file_shelf_core.h"
#include "media_lyrics_policy.h"
#include "media_session_core.h"
#include "usb_system_core.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void expect(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++gFailures;
    }
}

#define EXPECT(cond) expect((cond), #cond, __LINE__)

// ============================================================================
// 需求 1：SMTC 稳定会话锁定、切换自动暂停、不伪造 Seek、Repeat/Shuffle
// ============================================================================
void testMediaSessionCore() {
    using namespace island::media_session;

    // 1. 稳定会话 ID 分配与锁定：即使会话列表顺序漂移，仍按 stableKey 锁定原会话，不按整数槽位漂移
    std::vector<SessionDescriptor> initial{
        {.sourceAppId = L"Spotify.exe", .playing = true, .isCurrent = true},
        {.sourceAppId = L"CloudMusic.exe", .playing = false, .isCurrent = false},
        {.sourceAppId = L"Chrome.exe", .playing = true, .isCurrent = false},
    };
    assignStableSessionKeys(initial);
    EXPECT(initial[0].stableKey == L"spotify.exe");
    EXPECT(initial[1].stableKey == L"cloudmusic.exe");
    EXPECT(initial[2].stableKey == L"chrome.exe");

    auto sel0 = selectSession(initial, L"cloudmusic.exe");
    EXPECT(sel0.selectedIndex == 1);
    EXPECT(sel0.lockedKey == L"cloudmusic.exe");
    EXPECT(!sel0.lockCleared);

    // 顺序重排后，仍精准锁定 cloudmusic.exe（索引变为 2）
    std::vector<SessionDescriptor> reordered{
        {.sourceAppId = L"Chrome.exe", .playing = true, .isCurrent = false},
        {.sourceAppId = L"Spotify.exe", .playing = true, .isCurrent = true},
        {.sourceAppId = L"CloudMusic.exe", .playing = false, .isCurrent = false},
    };
    assignStableSessionKeys(reordered);
    auto selReordered = selectSession(reordered, L"cloudmusic.exe");
    EXPECT(selReordered.selectedIndex == 2);
    EXPECT(selReordered.lockedKey == L"cloudmusic.exe");

    // 2. 切换音源：循环到下一个会话，并计算需要自动暂停的其他播放中会话
    auto cycled = cycleLockedSession(reordered, L"cloudmusic.exe");
    EXPECT(cycled.selectedIndex == 0);
    EXPECT(cycled.lockedKey == L"chrome.exe");
    EXPECT(cycled.indicesToAutoPause.size() == 1u);
    EXPECT(cycled.indicesToAutoPause[0] == 1); // 仅暂停正在播放的 spotify.exe

    // 3. 锁定会话退出后自动解除锁定，并优先回落到当前正在播放的会话
    std::vector<SessionDescriptor> afterClose{
        {.sourceAppId = L"Edge.exe", .playing = false, .isCurrent = true},
        {.sourceAppId = L"foobar2000.exe", .playing = true, .isCurrent = false},
    };
    assignStableSessionKeys(afterClose);
    auto fallback = selectSession(afterClose, L"cloudmusic.exe");
    EXPECT(fallback.lockCleared);
    EXPECT(fallback.selectedIndex == 1);

    // 4. RepeatMode 合法循环（None -> Track -> List -> None）
    EXPECT(nextRepeatMode(RepeatMode::None) == RepeatMode::Track);
    EXPECT(nextRepeatMode(RepeatMode::Track) == RepeatMode::List);
    EXPECT(nextRepeatMode(RepeatMode::List) == RepeatMode::None);

    // 5. Seek 严格校验：SMTC 未开启 IsPlaybackPositionEnabled 时绝不伪造可拖拽
    EXPECT(!resolveSeekCapability({
        .hasGsmtcTimeline = true,
        .smtcPlaybackPositionEnabled = false,
        .hasSeekBounds = true,
        .durationSeconds = 240.0,
    }));
    EXPECT(!resolveSeekCapability({
        .hasGsmtcTimeline = false,
        .smtcPlaybackPositionEnabled = false,
        .hasSeekBounds = false,
        .durationSeconds = 240.0,
    }));
    EXPECT(resolveSeekCapability({
        .hasGsmtcTimeline = true,
        .smtcPlaybackPositionEnabled = true,
        .hasSeekBounds = true,
        .durationSeconds = 240.0,
    }));
}

// ============================================================================
// 需求 2A：默认音频输出设备切换（真实状态校验，绝不伪造成功）
// ============================================================================
void testAudioOutputDispatcher() {
    using namespace island::audio_output;

    std::string currentDefault = "{0.0.0.00000000}.{dev-speakers}";
    std::vector<AudioOutputDevice> fakeDevices{
        {.id = "{0.0.0.00000000}.{dev-speakers}", .name = "扬声器", .isDefaultConsole = true, .active = true},
        {.id = "{0.0.0.00000000}.{dev-headphones}", .name = "无线耳机", .isDefaultConsole = false, .active = true},
        {.id = "{0.0.0.00000000}.{dev-offline}", .name = "已断开显示器", .isDefaultConsole = false, .active = false},
    };

    // 正常切换 + 二次回查校验通过
    AudioOutputDispatcher okDispatcher(AudioOutputBackendAdapter{
        .listDevices = [&]() { return fakeDevices; },
        .setDefaultDevice = [&](const std::string& id) {
            currentDefault = id;
            AudioSwitchResult r{};
            r.ok = true;
            return r;
        },
        .queryCurrentDefaultId = [&]() -> std::optional<std::string> { return currentDefault; },
    });

    auto okRes = okDispatcher.switchDefaultOutput("{0.0.0.00000000}.{dev-headphones}");
    EXPECT(okRes.ok);
    EXPECT(okRes.deviceName == "无线耳机");
    EXPECT(currentDefault == "{0.0.0.00000000}.{dev-headphones}");

    // 负向用例：非法控制字符 / 不存在的设备 / 非活跃设备
    auto badId = okDispatcher.switchDefaultOutput("bad\x01id");
    EXPECT(!badId.ok);
    EXPECT(badId.errorCode == "INVALID_DEVICE_ID");

    auto missing = okDispatcher.switchDefaultOutput("{0.0.0.00000000}.{unknown}");
    EXPECT(!missing.ok);
    EXPECT(missing.errorCode == "DEVICE_NOT_FOUND");

    auto inactive = okDispatcher.switchDefaultOutput("{0.0.0.00000000}.{dev-offline}");
    EXPECT(!inactive.ok);
    EXPECT(inactive.errorCode == "DEVICE_INACTIVE");

    // 负向用例：底层谎报 ok=true 但二次回查默认设备未变化，必须判失败！
    AudioOutputDispatcher lyingDispatcher(AudioOutputBackendAdapter{
        .listDevices = [&]() { return fakeDevices; },
        .setDefaultDevice = [&](const std::string&) {
            AudioSwitchResult r{};
            r.ok = true;
            return r;
        },
        .queryCurrentDefaultId = [&]() -> std::optional<std::string> {
            return "{0.0.0.00000000}.{dev-speakers}";
        },
    });
    auto lied = lyingDispatcher.switchDefaultOutput("{0.0.0.00000000}.{dev-headphones}");
    EXPECT(!lied.ok);
    EXPECT(lied.errorCode == "STATE_VERIFICATION_FAILED");
}

// ============================================================================
// 需求 2B：USB 通知卡片真实盘符绑定与系统盘保护
// ============================================================================
void testUsbNoticeBinding() {
    using namespace island::usb_system;

    SystemDriveContext ctx{};
    ctx.systemDrive = 'C';
    ctx.windowsDrive = 'C';
    ctx.bootDrive = 'C';

    auto bE = buildUsbNoticeBinding("e:\\", ctx);
    EXPECT(bE.valid);
    EXPECT(bE.driveLetter == 'E');
    EXPECT(bE.driveRoot == "E:\\");
    EXPECT(bE.cardId == "usb:E:\\");
    EXPECT(bE.openAction == "open:E");
    EXPECT(bE.allowEject);
    EXPECT(bE.ejectAction == "eject:E");

    // 系统盘 C: 绝对禁止绑定安全弹出动作
    auto bC = buildUsbNoticeBinding("C:\\", ctx);
    EXPECT(bC.valid);
    EXPECT(!bC.allowEject);
    EXPECT(bC.ejectAction.empty());

    // 非法输入不得生成绑定
    auto bBad = buildUsbNoticeBinding("\\\\server\\share", ctx);
    EXPECT(!bBad.valid);
}

// ============================================================================
// 需求 2C：日历会议链接提取优先级（标准会议字段 + 主流会议域名，不误抓普通网页）
// ============================================================================
void testCalendarMeetingUrlExtraction() {
    using namespace island::calendar;

    // 1. 域名打分校验
    EXPECT(scoreMeetingUrlDomain("https://us05web.zoom.us/j/123456789") == 100);
    EXPECT(scoreMeetingUrlDomain("https://teams.microsoft.com/l/meetup-join/abc") == 100);
    EXPECT(scoreMeetingUrlDomain("https://meet.google.com/abc-defg-hij") == 100);
    EXPECT(scoreMeetingUrlDomain("https://meeting.tencent.com/dm/xyz123") == 100);
    EXPECT(scoreMeetingUrlDomain("https://vc.feishu.cn/j/987654321") == 100);
    EXPECT(scoreMeetingUrlDomain("https://meeting.dingtalk.com/j/abc") == 100);
    EXPECT(scoreMeetingUrlDomain("https://company.webex.com/meet/alice") == 100);
    EXPECT(scoreMeetingUrlDomain("https://meet.example.com/room-42") == 60);
    // 普通网页必须返回 0 分
    EXPECT(scoreMeetingUrlDomain("https://docs.example.com/agenda") == 0);
    EXPECT(scoreMeetingUrlDomain("https://github.com/Heiamer/DotIsle") == 0);

    // 2. 正文含普通网页链接 + 腾讯会议链接：必须忽略前面的普通网页，精准提取腾讯会议链接
    const std::string mixedText =
        "议程文档 https://docs.example.com/q4-plan 请提前阅读；"
        "入会地址：https://meeting.tencent.com/dm/888999000";
    EXPECT(extractMeetingUrlFromText(mixedText) == "https://meeting.tencent.com/dm/888999000");

    // 3. 正文仅含普通网页：不得误抓为会议链接
    const std::string onlyNormalWeb = "参考资料 https://github.com/Heiamer/DotIsle 和 https://example.com/blog";
    EXPECT(extractMeetingUrlFromText(onlyNormalWeb).empty());

    // 4. ICS 完整解析：X-GOOGLE-CONFERENCE / CONFERENCE 优先级高于普通 URL / DESCRIPTION
    const std::string ics =
        "BEGIN:VCALENDAR\r\n"
        "VERSION:2.0\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:loop-b-conf-1\r\n"
        "SUMMARY:架构评审\r\n"
        "DTSTART:20261228T100000Z\r\n"
        "DTEND:20261228T110000Z\r\n"
        "URL:https://docs.example.com/event-page\r\n"
        "X-GOOGLE-CONFERENCE:https://meet.google.com/aaa-bbbb-ccc\r\n"
        "DESCRIPTION:会议纪要 https://wiki.example.com/notes 以及备用 https://us02web.zoom.us/j/999\r\n"
        "END:VEVENT\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:loop-b-desc-only-web\r\n"
        "SUMMARY:纯文档提醒\r\n"
        "DTSTART:20261228T120000Z\r\n"
        "DTEND:20261228T130000Z\r\n"
        "DESCRIPTION:请查看 https://github.com/Heiamer/DotIsle\r\n"
        "END:VEVENT\r\n"
        "END:VCALENDAR\r\n";

    const int64_t winStart = 1798416000LL; // 2026-12-28 00:00:00Z
    const int64_t winEnd   = 1798502400LL; // 2026-12-29 00:00:00Z
    auto events = parseIcsEvents(ics, "src-1", "测试日历", winStart, winEnd);
    EXPECT(events.size() == 2u);
    if (events.size() == 2u) {
        EXPECT(events[0].meetingUrl == "https://meet.google.com/aaa-bbbb-ccc");
        EXPECT(events[1].meetingUrl.empty());
    }
}

// ============================================================================
// 需求 3A：蓝牙单设备连接/断开控制
// ============================================================================
void testBluetoothDeviceDispatcher() {
    using namespace island::bluetooth_device;

    std::vector<BluetoothDeviceInfo> devices{
        {.id = "bt:AABBCCDDEEFF", .name = "Sony WH-1000XM5", .address = "AABBCCDDEEFF", .paired = true, .connected = false, .isAudio = true},
        {.id = "bt:112233445566", .name = "MX Master 3S", .address = "112233445566", .paired = true, .connected = true, .isAudio = false},
    };

    BluetoothDeviceDispatcher dispatcher(BluetoothDeviceBackendAdapter{
        .listPairedDevices = [&]() { return devices; },
        .setConnected = [&](const BluetoothDeviceInfo& dev, bool connect) {
            for (auto& d : devices) {
                if (d.id == dev.id) d.connected = connect;
            }
            BluetoothDeviceResult r{};
            r.ok = true;
            r.currentConnected = connect;
            return r;
        },
    });

    // 连接耳机
    auto connRes = dispatcher.execute("bt:AABBCCDDEEFF", "connect");
    EXPECT(connRes.ok);
    EXPECT(!connRes.previousConnected);
    EXPECT(connRes.currentConnected);
    EXPECT(devices[0].connected);

    // Toggle 断开鼠标
    auto discRes = dispatcher.execute("112233445566", "toggle");
    EXPECT(discRes.ok);
    EXPECT(discRes.previousConnected);
    EXPECT(!discRes.currentConnected);
    EXPECT(!devices[1].connected);

    // 负向用例：未知设备 / 非法动作
    auto unknown = dispatcher.execute("bt:000000000000", "connect");
    EXPECT(!unknown.ok);
    EXPECT(unknown.errorCode == "DEVICE_NOT_FOUND");

    auto badAct = dispatcher.execute("bt:AABBCCDDEEFF", "explode");
    EXPECT(!badAct.ok);
    EXPECT(badAct.errorCode == "INVALID_ACTION");

    // 负向用例：底层谎报 ok=true 但状态未切换，必须拦回失败
    BluetoothDeviceDispatcher lyingBt(BluetoothDeviceBackendAdapter{
        .listPairedDevices = [&]() { return devices; },
        .setConnected = [&](const BluetoothDeviceInfo& dev, bool) {
            BluetoothDeviceResult r{};
            r.ok = true;
            r.currentConnected = dev.connected; // 未变化
            return r;
        },
    });
    auto lied = lyingBt.execute("bt:112233445566", "connect");
    EXPECT(!lied.ok);
    EXPECT(lied.errorCode == "STATE_VERIFICATION_FAILED");
}

// ============================================================================
// 需求 3B：低电告警状态机（迟滞 + 防抖 + 冷却去重 + 充电解除）
// ============================================================================
void testLowBatteryAlertStateMachine() {
    using namespace island::battery_alert;

    LowBatteryAlertStateMachine sm;
    LowBatteryConfig cfg{};
    cfg.hostLowThreshold = 20;
    cfg.hostRecoverThreshold = 25;
    cfg.peripheralLowThreshold = 15;
    cfg.peripheralRecoverThreshold = 22;
    cfg.debounceMs = 10'000;
    cfg.cooldownMs = 300'000;

    // t=0: 主机 20%（刚开始低于阈值，未满足 10s 防抖，不告警）
    auto a0 = sm.evaluate({{.deviceId = "host:battery", .name = "本机电池", .percent = 20, .isHost = true, .charging = false}}, 0, cfg);
    EXPECT(a0.empty());

    // t=5000: 仍在防抖窗口内，不告警
    auto a1 = sm.evaluate({{.deviceId = "host:battery", .name = "本机电池", .percent = 19, .isHost = true, .charging = false}}, 5'000, cfg);
    EXPECT(a1.empty());

    // t=10000: 持续达到防抖时长，首次告警！
    auto a2 = sm.evaluate({{.deviceId = "host:battery", .name = "本机电池", .percent = 19, .isHost = true, .charging = false}}, 10'000, cfg);
    EXPECT(a2.size() == 1u);
    EXPECT(a2[0].deviceId == "host:battery");
    EXPECT(a2[0].percent == 19);

    // t=20000..40000: 电量在 20% <-> 23% 抖动（未达到 25% 迟滞恢复阈值），绝不重复弹窗！
    auto a3 = sm.evaluate({{.deviceId = "host:battery", .name = "本机电池", .percent = 23, .isHost = true, .charging = false}}, 20'000, cfg);
    EXPECT(a3.empty());
    auto a4 = sm.evaluate({{.deviceId = "host:battery", .name = "本机电池", .percent = 19, .isHost = true, .charging = false}}, 40'000, cfg);
    EXPECT(a4.empty());

    // t=100000: 充电后解除锁存
    auto a5 = sm.evaluate({{.deviceId = "host:battery", .name = "本机电池", .percent = 20, .isHost = true, .charging = true}}, 100'000, cfg);
    EXPECT(a5.empty());

    // t=120000: 拔掉电源仍 18%，但在 300s 冷却期内，不重复打扰
    auto a6 = sm.evaluate({{.deviceId = "host:battery", .name = "本机电池", .percent = 18, .isHost = true, .charging = false}}, 120'000, cfg);
    EXPECT(a6.empty());
    auto a7 = sm.evaluate({{.deviceId = "host:battery", .name = "本机电池", .percent = 18, .isHost = true, .charging = false}}, 135'000, cfg);
    EXPECT(a7.empty());

    // t=320000: 超过冷却期（320s - 10s = 310s >= 300s）且已持续低于阈值，重新告警！
    auto a8 = sm.evaluate({{.deviceId = "host:battery", .name = "本机电池", .percent = 17, .isHost = true, .charging = false}}, 320'000, cfg);
    EXPECT(a8.size() == 1u);

    // 无线外设独立阈值测试（15% 低电）
    auto p0 = sm.evaluate({{.deviceId = "bt:buds", .name = "耳机", .percent = 14, .isHost = false, .charging = false}}, 400'000, cfg);
    EXPECT(p0.empty());
    auto p1 = sm.evaluate({{.deviceId = "bt:buds", .name = "耳机", .percent = 14, .isHost = false, .charging = false}}, 410'000, cfg);
    EXPECT(p1.size() == 1u);
    EXPECT(!p1[0].isHost);
    EXPECT(p1[0].deviceId == "bt:buds");
}

// ============================================================================
// 需求 4：FileShelf 拖出效果/TTL/置顶保护 & Clipboard 自动粘贴/直接拖出
// ============================================================================
void testFileShelfAndClipboardCore() {
    using namespace island::file_shelf_core;

    // 1. 拖出效果合并（优先采用 CFSTR_PERFORMEDDROPEFFECT）
    EXPECT(resolveEffectiveDropEffect(kDropEffectNone, kDropEffectMove) == kDropEffectMove);
    EXPECT(resolveEffectiveDropEffect(kDropEffectCopy, kDropEffectNone) == kDropEffectCopy);

    // 2. 拖出后自动清理：置顶项永不清理；取消拖放不清理；MOVE 或 autoClearAfterDrag 清理非置顶项
    EXPECT(!shouldAutoClearAfterDrag(true, kDropEffectCopy, true));
    EXPECT(!shouldAutoClearAfterDrag(true, kDropEffectMove, true));
    EXPECT(!shouldAutoClearAfterDrag(true, kDropEffectNone, false));
    EXPECT(shouldAutoClearAfterDrag(true, kDropEffectCopy, false));
    EXPECT(!shouldAutoClearAfterDrag(false, kDropEffectCopy, false));
    EXPECT(shouldAutoClearAfterDrag(false, kDropEffectMove, false));

    // 3. TTL 过期清理同样保护置顶项
    const std::vector<ShelfMeta> metas{
        {.id = "expired-unpinned", .addedAtEpoch = 1000, .missing = false, .pinned = false},
        {.id = "expired-pinned", .addedAtEpoch = 1000, .missing = false, .pinned = true},
        {.id = "fresh-unpinned", .addedAtEpoch = 9000, .missing = false, .pinned = false},
    };
    const auto expired = collectExpiredIds(metas, 10000, 1u);
    EXPECT(expired.size() == 1u);
    EXPECT(expired[0] == "expired-unpinned");

    // 4. 剪贴板焦点恢复自动粘贴决策（绝不伪造成功）
    using namespace island::clipboard_core;
    auto pMissing = planAutoPaste(false, false, 0x1234, 0x9999, true);
    EXPECT(!pMissing.canPaste && pMissing.errorCode == "ENTRY_NOT_FOUND");

    auto pNoTarget = planAutoPaste(true, true, 0, 0x9999, false);
    EXPECT(!pNoTarget.canPaste && pNoTarget.copiedOnly && pNoTarget.errorCode == "NO_TARGET_WINDOW");

    auto pSelf = planAutoPaste(true, true, 0x9999, 0x9999, true);
    EXPECT(!pSelf.canPaste && pSelf.copiedOnly && pSelf.errorCode == "NO_TARGET_WINDOW");

    auto pOk = planAutoPaste(true, true, 0x1234, 0x9999, true);
    EXPECT(pOk.canPaste && !pOk.copiedOnly);

    // 5. 剪贴板图片/文件条目直接拖出路径解析
    auto imgPaths = resolveDraggablePaths(ClipboardKind::Image, "C:\\cache\\img_01.bmp", {});
    EXPECT(imgPaths.size() == 1u && imgPaths[0] == "C:\\cache\\img_01.bmp");

    auto filePaths = resolveDraggablePaths(ClipboardKind::Files, "", {"C:\\a.txt", "C:\\a.txt", "C:\\b.pdf"});
    EXPECT(filePaths.size() == 2u);

    auto txtPaths = resolveDraggablePaths(ClipboardKind::Text, "C:\\ignored.bmp", {"C:\\ignored.txt"});
    EXPECT(txtPaths.empty());
}

// ============================================================================
// Batch 7 Item 3：在线歌词触发/合并策略与本地歌词保护（严禁误清）
// ============================================================================
void testMediaLyricsPolicyStateMachine() {
    using namespace island::media_lyrics;

    // 1. 首帧已有本地/缓存歌词且有真实时间轴 -> 不清歌词、不发在线请求
    {
        OnlineLyricsTriggerInput in{};
        in.hasTitle = true;
        in.onlineLyricsEnabled = true;
        in.hasLyrics = true;
        in.hasRealTimeline = true;
        in.sampleDuration = 210.0;
        in.currentSource = LyricsSourceKind::LocalOrCache;
        const auto d = evaluateOnlineLyricsTrigger(in);
        EXPECT(!d.clearExistingLyrics);
        EXPECT(!d.shouldRequest);
    }

    // 2. 首帧已有本地/缓存歌词但缺少真实时间轴且 duration == 0 -> 仅发在线请求补时长，严禁清现有歌词！
    {
        OnlineLyricsTriggerInput in{};
        in.hasTitle = true;
        in.onlineLyricsEnabled = true;
        in.hasLyrics = true;
        in.hasRealTimeline = false;
        in.sampleDuration = 0.0;
        in.enrichedDuration = 0.0;
        in.currentSource = LyricsSourceKind::LocalOrCache;
        const auto d = evaluateOnlineLyricsTrigger(in);
        EXPECT(!d.clearExistingLyrics);
        EXPECT(d.shouldRequest);
        EXPECT(d.advanceLyricsGen);
    }

    // 3. 延迟到达 exact songId：若当前仅有模糊在线歌词 -> 不清现有歌词，触发精确 songId 升级
    {
        OnlineLyricsTriggerInput in{};
        in.hasTitle = true;
        in.onlineLyricsEnabled = true;
        in.onlineAttempted = true;
        in.hasLyrics = true;
        in.hasRealTimeline = true;
        in.sampleDuration = 200.0;
        in.songIdArrived = true;
        in.currentSource = LyricsSourceKind::OnlineFuzzy;
        const auto d = evaluateOnlineLyricsTrigger(in);
        EXPECT(!d.clearExistingLyrics);
        EXPECT(d.shouldRequest);
        EXPECT(d.advanceLyricsGen);
    }

    // 4. 延迟到达 exact songId：若当前已有本地/缓存歌词且无需补时长 -> 不清、不重查
    {
        OnlineLyricsTriggerInput in{};
        in.hasTitle = true;
        in.onlineLyricsEnabled = true;
        in.onlineAttempted = true;
        in.hasLyrics = true;
        in.hasRealTimeline = true;
        in.sampleDuration = 200.0;
        in.songIdArrived = true;
        in.currentSource = LyricsSourceKind::LocalOrCache;
        const auto d = evaluateOnlineLyricsTrigger(in);
        EXPECT(!d.clearExistingLyrics);
        EXPECT(!d.shouldRequest);
    }

    // 5. 合并策略：断网/空返回永不覆盖现有歌词；本地歌词不被在线覆盖但可吸收时长；精确 songId 可升级模糊歌词
    {
        OnlineLyricsMergeInput m{};
        m.currentSource = LyricsSourceKind::LocalOrCache;
        m.hasCurrentLyrics = true;
        m.incomingHasLrc = true;
        m.incomingExactSongId = true;
        m.incomingDurationSeconds = 245.0;
        const auto rLocal = evaluateOnlineLyricsMerge(m);
        EXPECT(!rLocal.shouldReplaceLyrics);
        EXPECT(rLocal.nextSource == LyricsSourceKind::LocalOrCache);
        EXPECT(rLocal.shouldUpdateDuration);

        m.currentSource = LyricsSourceKind::OnlineFuzzy;
        m.incomingHasLrc = false;
        m.incomingDurationSeconds = 0.0;
        const auto rEmpty = evaluateOnlineLyricsMerge(m);
        EXPECT(!rEmpty.shouldReplaceLyrics);
        EXPECT(!rEmpty.shouldUpdateDuration);

        m.incomingHasLrc = true;
        m.incomingExactSongId = true;
        const auto rUpgrade = evaluateOnlineLyricsMerge(m);
        EXPECT(rUpgrade.shouldReplaceLyrics);
        EXPECT(rUpgrade.nextSource == LyricsSourceKind::OnlineExactSongId);

        // 无歌词时直接采纳非空模糊在线歌词
        m.currentSource = LyricsSourceKind::None;
        m.hasCurrentLyrics = false;
        m.incomingExactSongId = false;
        const auto rInitial = evaluateOnlineLyricsMerge(m);
        EXPECT(rInitial.shouldReplaceLyrics);
        EXPECT(rInitial.nextSource == LyricsSourceKind::OnlineFuzzy);
    }
}

} // namespace

int main() {
    testMediaSessionCore();
    testAudioOutputDispatcher();
    testUsbNoticeBinding();
    testCalendarMeetingUrlExtraction();
    testBluetoothDeviceDispatcher();
    testLowBatteryAlertStateMachine();
    testFileShelfAndClipboardCore();
    testMediaLyricsPolicyStateMachine();

    if (gFailures > 0) {
        std::cerr << "loop_b_media_efficiency_test failed with " << gFailures << " error(s).\n";
        return EXIT_FAILURE;
    }
    std::cout << "loop_b_media_efficiency_test passed all assertions.\n";
    return EXIT_SUCCESS;
}
