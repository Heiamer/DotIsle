#include "store.h"
#include "tracking.h"
#include "notifications.h"
#include "devices.h"
#include "displays.h"
#include "renderer.h"
#include "taskbar.h"
#include "system.h"
#include "battery.h"
#include "qq_transport.h"
#include "online_lyrics.h"
#include "lyrics.h"
#include "netease_cdp.h"
#include "activation.h"
#include "sound.h"
#include "sources.h"
#include "model.h"
#include "display_link.h"
#include "telemetry.h"
#include "utf8_util.h"
#include "widget_grid.h"
#include <dwrite.h>
#include <wincrypt.h>
#include <wincodec.h>
#include <wrl/client.h>
#include "quick_bar_model.h"
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_set>

using namespace island;

namespace island {
Text sanitizeToastText(View input, size_t maxCodePoints);
void formatToastNotification(const std::vector<Text>& elements, bool extractOtp, Text& detailOut, Text& otpOut);
} // namespace island

static void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

static void checkHotkey() {
    expect(Shortcut::parse(L" shift + control + F03").label == L"Ctrl+Shift+F3", "hotkey normalization");
    expect(Shortcut::parse(L"meta+alt+R").label == L"Alt+Win+R", "hotkey aliases");
    expect(!Shortcut::parse(L"").key, "disable hotkey");
    for (auto invalid : {L"Q", L"Shift+Ctrl", L"Ctrl++A", L"Win+F25", L"Alt+1+2", L"Shift+F0"}) {
        try {
            Shortcut::parse(invalid);
            throw std::runtime_error("accepted invalid hotkey");
        } catch (const wchar_t*) {}
    }
    QuickBinding binding;
    auto key = Shortcut::parse(L"Ctrl+Shift+Alt+F23");
    auto expandKey = Shortcut::parse(L"Ctrl+Shift+Alt+F22");
    auto toggleKey = Shortcut::parse(L"Ctrl+Shift+Alt+F21");
    auto cycleKey = Shortcut::parse(L"Ctrl+Shift+Alt+F20");
    binding.change(key);
    expect(binding.active(), "hotkey not registered");
    expect(PostThreadMessageW(GetCurrentThreadId(), WM_HOTKEY, 80, MAKELPARAM(key.modifiers, key.key)) &&
               binding.pressed(),
           "hotkey routing");

    // Multi-slot registration with distinct IDs and duplicate rejection
    binding.change(HotkeySlot::islandExpand, expandKey);
    binding.change(HotkeySlot::islandToggleVisible, toggleKey);
    binding.change(HotkeySlot::islandCycle, cycleKey);
    expect(binding.active(HotkeySlot::quickReminder) && binding.active(HotkeySlot::islandExpand) &&
               binding.active(HotkeySlot::islandToggleVisible) && binding.active(HotkeySlot::islandCycle),
           "multi-slot registration");
    expect(binding.id(HotkeySlot::quickReminder) != binding.id(HotkeySlot::islandExpand) &&
               binding.id(HotkeySlot::islandExpand) != binding.id(HotkeySlot::islandToggleVisible) &&
               binding.id(HotkeySlot::islandToggleVisible) != binding.id(HotkeySlot::islandCycle),
           "distinct hotkey ids");
    try {
        binding.change(HotkeySlot::islandCycle, expandKey);
        throw std::runtime_error("accepted duplicate hotkey across slots");
    } catch (const wchar_t*) {}
    expect(binding.active(HotkeySlot::islandCycle), "duplicate rejection cleared existing slot");

    // Single-pass WM_HOTKEY draining across multiple slots
    expect(PostThreadMessageW(GetCurrentThreadId(), WM_HOTKEY, binding.id(HotkeySlot::islandExpand),
                              MAKELPARAM(expandKey.modifiers, expandKey.key)) &&
               PostThreadMessageW(GetCurrentThreadId(), WM_HOTKEY, binding.id(HotkeySlot::islandToggleVisible),
                                  MAKELPARAM(toggleKey.modifiers, toggleKey.key)) &&
               PostThreadMessageW(GetCurrentThreadId(), WM_HOTKEY, binding.id(HotkeySlot::islandCycle),
                                  MAKELPARAM(cycleKey.modifiers, cycleKey.key)),
           "queue multi-slot hotkeys");
    unsigned hits = binding.poll();
    expect((hits & QuickBinding::bit(HotkeySlot::islandExpand)) != 0 &&
               (hits & QuickBinding::bit(HotkeySlot::islandToggleVisible)) != 0 &&
               (hits & QuickBinding::bit(HotkeySlot::islandCycle)) != 0 &&
               (hits & QuickBinding::bit(HotkeySlot::quickReminder)) == 0,
           "single-pass multi-slot routing");
    expect(binding.poll() == 0, "hotkey queue not drained in single pass");

    // Clean unregister of all slots
    binding.change(HotkeySlot::quickReminder, {});
    binding.change(HotkeySlot::islandExpand, {});
    binding.change(HotkeySlot::islandToggleVisible, {});
    binding.change(HotkeySlot::islandCycle, {});
    expect(!binding.active() && !binding.active(HotkeySlot::islandExpand) &&
               !binding.active(HotkeySlot::islandToggleVisible) && !binding.active(HotkeySlot::islandCycle) &&
               !binding.pressed(),
           "hotkey teardown");
    for (const auto& released : {key, expandKey, toggleKey, cycleKey}) {
        expect(RegisterHotKey(nullptr, 89, released.modifiers, released.key) != FALSE, "hotkey not released");
        UnregisterHotKey(nullptr, 89);
    }

    Settings server;
    server.name = L"LyricIsland.Settings.test.dialog";
    server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    auto host =
        CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "quick reminder host");
    Model model(server, host);
    QuickDialog quick(server);
    auto dialog = quick.open(false);
    expect(dialog && !IsWindowVisible(dialog), "hidden direct2d quick reminder bar");
    auto submit = [&] {
        quick.submitForTest();
        model.input();
        quick.receive();
    };
    quick.setInputTextForTest(L"20分钟后喝水");
    submit();
    quick.setInputTextForTest(L"明天8:00出门");
    submit();
    expect(quick.isOpen() && !quick.statusTextForTest().empty(), "edited preview committed stale draft");
    submit();
    Object state;
    model.snapshot(state);
    expect(!quick.isOpen() && state.GetNamedArray(L"todos").Size() == 1 &&
               field(state.GetNamedArray(L"todos").GetObjectAt(0), L"title") == L"出门",
           "direct2d quick reminder confirmation");
    DestroyWindow(host);
}

static void checkSources() {
    MediaPolicy policy;
    policy.ignored = {L"Browser", L"Netease"};
    expect(policy.allows(L"unknown.exe", {}) && !policy.allows(L"explorer.exe", {}), "default player selection");
    expect(!policy.allows(L"CloudMusic.exe", {}) && !policy.allows(L"Chrome.exe", {}), "player exclusions");
    policy.browser = true;
    policy.selectedOnly = true;
    policy.selected = {L"QQMusic", L"Spotify", L"Foobar2000", L"player"};
    expect(!policy.allows(L"unknown.exe", {}) && policy.allows(L"MSedge.exe", {}), "independent browser option");
    expect(policy.allows(L"C:\\Apps\\QQMusic.exe", {}) && policy.allows(L"SpotifyAB.SpotifyMusic!App", {}),
           "player alias");
    expect(policy.allows(L"foobar2000.exe", {}) && policy.allows(L"Company.Player!App", {}), "player components");
    expect(!policy.allows(L"QQMusic.exe", L"island_media_fixture"), "escaped session pin");
    Text title = L" Artist – Track ", artist;
    normalizeMetadata(L"kwmusic.exe", title, artist);
    expect(title == L"Track" && artist == L"Artist", "player metadata split");
    title = L"Artist - Track";
    artist.clear();
    normalizeMetadata(L"other.exe", title, artist);
    expect(artist.empty() && title == L"Artist - Track", "unknown player title modified");
}

static void checkSounds() {
    for (auto kind : {L"Soft", L"Glass", L"Bell", L"Connect", L"Bubble", L"Bloom", L"Ripple", L"Breeze", L"Wood",
                      L"Rise", L"Drop", L"Finish"}) {
        auto full = Chime::builtin(kind, 100), half = Chime::builtin(kind, 50), silent = Chime::builtin(kind, 0);
        expect(full.channels == 1 && full.rate == 44100 && full.samples.size() >= 7056 && full.samples.size() <= 17640,
               "cue format");
        expect(full.samples.size() == half.samples.size() && full.samples.size() == silent.samples.size(),
               "cue length");
        expect(std::ranges::max(full.samples) > 1000, "silent source");
        for (size_t index = 0; index < full.samples.size(); ++index)
            expect(!silent.samples[index] && half.samples[index] == full.samples[index] / 2, "PCM gain");
    }
    std::vector<uint8_t> wave{'R', 'I', 'F', 'F', 50,   0,    0, 0,   'W', 'A',  'V', 'E', 'J', 'U', 'N',
                              'K', 1,   0,   0,   0,    1,    0, 'f', 'm', 't',  ' ', 16,  0,   0,   0,
                              1,   0,   2,   0,   0x40, 0x1f, 0, 0,   0,   0x7d, 0,   0,   4,   0,   16,
                              0,   'd', 'a', 't', 'a',  4,    0, 0,   0,   0,    128, 255, 127};
    expect(Chime::decode(wave, 50).samples == std::vector<int16_t>{-16384, 16383}, "stereo and odd padding");
    for (auto index : {0, 4, 16, 26, 30, 32, 34, 38, 42, 44, 50, 53}) {
        auto invalid = wave;
        invalid[index] = 255;
        try {
            Chime::decode(invalid, 100);
            throw std::runtime_error("accepted malformed wave");
        } catch (const wchar_t*) {}
    }
    Sounds output;
    Object settings;
    Sounds::defaults(settings);
    settings.SetNamedValue(L"TodoSoundEnabled", flag(false));
    settings.SetNamedValue(L"TodoSound", str(L"missing"));
    output.play(settings, L"Todo", true);
    output.play(settings, L"Notification", true);
    expect(!output.active(), "muted or disabled cue opened an output");
}

static void checkDisplays() {
    auto list = displays();
    expect(!list.empty() && list.front().primary, "primary display not found");
    for (const auto& screen : list) {
        expect(resolveDisplay(list, screen.id) == &screen && resolveDisplay(list, screen.device) == &screen,
               "display identity");
    }
    expect(resolveDisplay(list, L"unplugged") == &list.front(), "missing display fallback");
    auto bounds = placement({-1920, 0, 0, 1040}, 144, true, 0, 1, 0);
    expect(bounds.left == -1920 && bounds.bottom == 1040 && bounds.right == -1920 + std::lround(canvasWidth * 1.5),
           "negative monitor clamping");
    bounds = placement({0, 60, 1280, 1024}, 120, false, 0.8, 0.4, 6);
    expect(bounds.left == std::lround(640.0 - canvasWidth * 1.25 / 2.0) && bounds.top == 50,
           "fixed placement should ignore saved drag");
}

static void checkDevices() {
    DeviceQueue queue;
    Devices existing{{L"audio:A", {DeviceKind::headphones, L"Stereo"}}};
    queue.baseline = existing;
    existing.begin()->second.label = L"Hands-free";
    queue.reconcile(existing, true);
    expect(queue.alerts.empty(), "profile change announced");
    existing.emplace(L"pad:B", DeviceEntry{DeviceKind::gamepad, L""});
    queue.reconcile(existing, true);
    queue.reconcile(existing, true);
    expect(queue.alerts.size() == 1 && queue.alerts.front().device == DeviceKind::gamepad,
           "duplicate or missing arrival");
    existing.erase(L"pad:B");
    queue.reconcile(existing, false);
    queue.reconcile({}, true);
    expect(queue.alerts.size() == 2 && !queue.alerts.back().running && queue.alerts.back().detail == L"Hands-free",
           "removal filter");
    auto window =
        CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(window != nullptr, "message-only device window");
    auto config = Object::Parse(LR"({"DeviceRemindersEnabled":true,"DeviceDisconnectRemindersEnabled":true,
        "HeadphoneConnectionRemindersEnabled":true,"SpeakerConnectionRemindersEnabled":true,"GamepadConnectionRemindersEnabled":true,
        "MouseConnectionRemindersEnabled":true,"KeyboardConnectionRemindersEnabled":true})");
    DeviceWatch watch;
    for (int pass = 0; pass < 2; ++pass) {
        watch.poll(window, config, true, GetTickCount64());
        expect(watch.active() && watch.queue.alerts.empty(), "device baseline should be silent");
        watch.dirty();
        watch.poll(window, config, false, GetTickCount64());
        expect(!watch.active() && watch.queue.baseline.empty() && watch.queue.alerts.empty(), "device teardown");
    }
    // Verify 3-second fallback timer is removed and 600 ms dirty() debounce drives rescans
    {
        DeviceWatch eventWatch;
        Devices simulated{{L"audio:A", {DeviceKind::headphones, L"Headset"}}};
        bool shouldFail = false;
        eventWatch.setScanner([&](Devices& out) {
            if (shouldFail) return false;
            out = simulated;
            return true;
        });
        const ULONGLONG t0 = 100000;
        eventWatch.poll(window, config, true, t0);
        expect(eventWatch.active() && eventWatch.scanCount() == 1 && !eventWatch.nextDue(), "initial device scan once");
        for (ULONGLONG dt = 1000; dt <= 60000; dt += 3000) {
            eventWatch.poll(window, config, true, t0 + dt);
        }
        expect(eventWatch.scanCount() == 1, "device watch must not rescan on 3-second timer when idle");
        simulated.emplace(L"usb:B", DeviceEntry{DeviceKind::usb, L"Flash Drive"});
        eventWatch.dirty(t0 + 60000);
        expect(eventWatch.nextDue().has_value() && *eventWatch.nextDue() == t0 + 60600,
               "dirty schedules 600ms debounce");
        eventWatch.poll(window, config, true, t0 + 60599);
        expect(eventWatch.scanCount() == 1, "debounce prevented early scan");
        eventWatch.dirty(t0 + 60300);
        eventWatch.poll(window, config, true, t0 + 60899);
        expect(eventWatch.scanCount() == 1, "coalesced debounce extended window");
        eventWatch.poll(window, config, true, t0 + 60900);
        expect(eventWatch.scanCount() == 2 && !eventWatch.nextDue() && eventWatch.queue.alerts.size() == 1,
               "devicesChanged triggered single debounced scan");
        shouldFail = true;
        eventWatch.dirty(t0 + 61000);
        eventWatch.poll(window, config, true, t0 + 61600);
        expect(!eventWatch.active() && eventWatch.nextDue().has_value() && *eventWatch.nextDue() == t0 + 91600,
               "failed scan schedules 30s retry");
    }
    DestroyWindow(window);
}

static void checkLayout() {
    Playback sample;
    sample.line = L"当前句";
    sample.nextLine = L"下一句";
    sample.translation = L"译文";
    expect(sample.secondaryLyric(true, false) == L"译文", "translation depends on next-line toggle");
    expect(sample.secondaryLyric(true, true) == L"译文", "translation priority");
    expect(sample.secondaryLyric(false, true) == L"下一句", "next line without translation");
    expect(sample.secondaryLyric(false, false).empty(), "single line");
    sample.translation.clear();
    expect(sample.secondaryLyric(true, true) == L"下一句", "missing translation fallback");
    sample.nextLine = sample.line;
    expect(sample.secondaryLyric(true, true).empty(), "duplicate lyric");
    sample.line.clear();
    expect(sample.secondaryLyric(true, true).empty(), "instrumental intro");
    const auto quota = ActivityLayout::quotaButtons(404, 168);
    expect(ActivityLayout::hit(Card::quota, 404, 168, quota[0].left + quota[0].width - 5, 135, true) ==
               Control::primary,
           "quota refresh inner edge");
    expect(ActivityLayout::hit(Card::quota, 404, 168, quota[1].left + 5, 135, true) == Control::auxiliary,
           "quota settings inner edge");
    expect(ActivityLayout::hit(Card::timer, 404, 168, 48, 135, true) == Control::primary, "full-width timer actions");
    auto draft = defaultLayout();
    draft.SetNamedValue(L"enabled", flag(true));
    draft.SetNamedValue(L"elements",
                        Array::Parse(LR"([{"element":6,"x":40,"y":84,"width":300},{"element":36,"x":220,"y":300}])"));
    auto layout = layoutGeometry(draft, 14);
    expect(panelHit(layout, 44, 86) == Control::seek && panelHit(layout, 348, 86) == Control::surface, "seek geometry");
    expect(panelHit(layout, 245, 124) == Control::play && panelHit(layout, 202, 128) != Control::play,
           "moved button geometry");
    draft.GetNamedArray(L"modules").GetObjectAt(4).SetNamedValue(L"visible", flag(false));
    for (unsigned alignment : {0u, 1u, 2u}) {
        draft.SetNamedValue(L"alignment", num(alignment));
        layout = layoutGeometry(draft, 20);
        expect(!layout.boxes[6].width && !layout.boxes[7].height, "hidden progress came back");
        expect(layout.boxes[38].width && layout.boxes[39].width, "missing controls");
        for (auto box : layout.boxes)
            expect(box.left >= 0 && box.top >= 0 && box.left + box.width <= 404 && box.top + box.height <= 168,
                   "layout exceeds panel");
    }
}

static void checkTimers() {
    Focus focus;
    Object reply;
    focus.operate(L"timerCreate", Object::Parse(LR"({"mode":"pomodoro","focus":2,"rest":1,"rounds":2})"), reply);
    focus.operate(L"timerCreate", Object::Parse(LR"({"mode":"countdown","duration":3})"), reply);
    focus.operate(L"timerCreate", Object::Parse(LR"({"mode":"stopwatch"})"), reply);
    focus.operate(L"timerCreate", Object::Parse(LR"({"mode":"workflow","stages":[{"seconds":60},{"seconds":120}]})"),
                  reply);
    expect(focus.focused(70000) == 62000, "focus measurement crossed a phase boundary");
    expect(!focus.advance(1999), "early completion");
    expect(focus.advance(3600000), "sleep gap did not advance clocks");
    auto items = focus.list();
    auto timer = items.GetObjectAt(0);
    expect(field(timer, L"phase") == L"rest" && field(timer, L"clock") == L"00:01" &&
               timer.GetNamedNumber(L"elapsedMs") == 0,
           "sleep consumed unseen rest");
    expect(items.GetObjectAt(1).GetNamedBoolean(L"finished"), "countdown did not finish");
    expect(field(items.GetObjectAt(2), L"clock") == L"01:00:01", "stopwatch drifted");
    auto flow = items.GetObjectAt(3);
    expect(workflowOf(flow).GetNamedBoolean(L"waiting") && !flow.GetNamedBoolean(L"running"), "workflow should wait");
    expect(!focus.advance(999) && focus.advance(1), "rest duration");
    expect(focus.list().GetObjectAt(0).GetNamedNumber(L"round") == 2, "wrong focus round");
    expect(focus.advance(2000) && !focus.advance(2000), "final phase fired twice");
    auto action = Object::Parse(LR"({"action":"next","revision":2})");
    action.SetNamedValue(L"id", flow.Lookup(L"id"));
    focus.operate(L"timerAction", action, reply);
    expect(field(focus.list().GetObjectAt(3), L"clock") == L"02:00", "next stage missing");
    bool stale = false;
    try {
        focus.operate(L"timerAction", action, reply);
    } catch (const wchar_t*) {
        stale = true;
    }
    expect(stale, "stale action accepted");
}

static void checkTasks() {
    Tasks tasks;
    tasks.today = L"2028-02-28";
    tasks.now = L"23:55";
    Object result;
    auto item = Object::Parse(LR"({"title":"喝水","date":"2028-02-28","time":"23:55","daily":true})");
    tasks.operate(L"todoSave", item, result);
    auto id = field(result, L"id");
    expect(tasks.poll() == id && tasks.poll().empty(), "daily delivery repeated");
    item.SetNamedValue(L"id", str(id));
    item.SetNamedValue(L"minutes", num(10));
    tasks.operate(L"todoSnooze", item, result);
    tasks.today = L"2028-02-29";
    tasks.now = L"00:05";
    expect(tasks.poll() == id && tasks.poll().empty(), "snooze repeated");
    tasks.now = L"23:55";
    expect(tasks.poll() == id, "snooze consumed next day");
    tasks.operate(L"todoComplete", item, result);
    expect(tasks.list().GetObjectAt(0).GetNamedBoolean(L"completed"), "completion");
    tasks.today = L"2028-03-01";
    expect(!tasks.list().GetObjectAt(0).GetNamedBoolean(L"completed"), "daily reset");
    tasks.quick(L"quickReminderPreview", Object::Parse(LR"({"text":"20分钟后喝水"})"), result);
    expect(field(result, L"date") == L"2028-03-02" && field(result, L"time") == L"00:15", "relative reminder");
}

static void checkTracking() {
    Statistics stats;
    Object state;
    stats.load({}, L"2028-02-28");
    stats.record(L"2028-02-29", 1000, 2000, true, 4000);
    stats.record(L"2028-02-29", 2000, 1000, false, 0);
    stats.snapshot(state);
    auto screen = state.GetNamedObject(L"screenTime");
    expect(screen.GetNamedNumber(L"todayMs") == 1000 && screen.GetNamedNumber(L"yesterdayMs") == 1000 &&
               screen.GetNamedNumber(L"todayObservedMs") == 2000,
           "midnight split");
    expect(state.GetNamedObject(L"focusStats").GetNamedArray(L"week").GetNumberAt(6) == 4000, "focus day");
    Tasks clock;
    clock.today = L"2028-02-29";
    clock.now = L"09:00";
    Rules rules;
    rules.load({}, clock.today);
    auto draft = Object::Parse(
        LR"({"name":"editor","message":"take a break","executablePath":"C:/Apps/Editor.exe","thresholdMinutes":10})");
    rules.operate(L"appRuleSave", draft, state);
    draft.SetNamedValue(L"trigger", str(L"foregroundDaily"));
    rules.operate(L"appRuleSave", draft, state);
    Text editor = L"c:\\apps\\editor.EXE";
    auto step = [&](Text path, double ms, bool allow = true) { rules.sample(clock, path, ms, true, true, allow); };
    step(editor, 0);
    step(L"", 0);
    step(editor, 0, false);
    step(editor, 0);
    expect(rules.alerts.empty(), "startup or paused enter replayed");
    step(L"", 0);
    step(editor, 0);
    step(L"", 0);
    step(editor, 0);
    expect(rules.alerts.size() == 1, "enter cooldown");
    step(editor, 599999);
    expect(rules.alerts.size() == 1, "daily fired early");
    step(editor, 1);
    step(editor, 20000);
    expect(rules.alerts.size() == 2, "daily fired twice");
    draft.SetNamedValue(L"id", state.Lookup(L"id"));
    draft.SetNamedValue(L"action", str(L"snoozeForeground10"));
    rules.operate(L"appRuleAction", draft, state);
    step(editor, 599999);
    expect(rules.alerts.size() == 1, "snooze fired early");
    step(editor, 1);
    expect(rules.alerts.size() == 2, "snooze lost");
    rules.stop();
    expect(!rules.monitoring && rules.current.empty() && rules.alerts.empty(), "disabled rule still active");
}

static void checkNotifications() {
    expect(Notifications::extractVerificationCode(L"【DotIsle】您的验证码是 482910，5分钟内有效") == L"482910",
           "chinese otp extraction");
    expect(Notifications::extractVerificationCode(L"Your login code is 7391.") == L"7391", "english otp extraction");
    expect(Notifications::extractVerificationCode(L"今天共走了 12345 步").empty(), "non-otp number ignored");
    SystemMetrics metrics;
    metrics.sample(GetTickCount64() + 5000);
    expect(metrics.memPercent >= 0 && metrics.memPercent <= 100, "system memory percent");
    expect(metrics.memTotalGib > 0 && metrics.memUsedGib >= 0 && metrics.memUsedGib <= metrics.memTotalGib,
           "system memory capacity");
    auto weather = Weather::parse(
        L"哈尔滨",
        Object::Parse(
            LR"({"current_condition":[{"temp_C":"-7","weatherCode":"326"}],"weather":[{"maxtempC":"0","mintempC":"-15"}]})"));
    expect(weather.GetNamedNumber(L"temperature") == -7 && weather.GetNamedNumber(L"high") == 0 &&
               weather.GetNamedNumber(L"low") == -15 && weather.GetNamedNumber(L"code") == 71,
           "weather temperature and snow");
    for (const auto& bat : queryWirelessBatteries()) {
        expect(bat.percent >= 0 && bat.percent <= 100 && !bat.name.empty(), "wireless battery range");
    }
    QqTransport qq;
    expect(!qq.acceptMessage(R"({"reply":"login","code":1})", 1000), "qq rejected non-zero login");
    expect(qq.acceptMessage(R"({"reply":"login","code":0})", 1000), "qq login accepted");
    expect(qq.acceptMessage(
               R"({"notify":"song","data":{"title":"Song","singer":"Artist","album":"Album","mid":"abc12345"}})", 1010),
           "qq song");
    expect(qq.acceptMessage(R"({"notify":"status","data":{"value":3}})", 1020), "qq playing");
    expect(qq.acceptMessage(R"({"notify":"progress","data":{"duration":180000,"playtime":45000}})", 1030),
           "qq progress");
    expect(qq.acceptMessage(R"({"notify":"lyric","data":{"text":"Hello QQ"}})", 1040), "qq lyric");
    auto q = qq.current();
    expect(q && q->title == L"Song" && q->artist == L"Artist" && q->songId == L"qq:abc12345" && q->playing &&
               q->duration == 180. && q->position == 45. && q->lyric == L"Hello QQ",
           "qq snapshot");
    expect(qq.acceptMessage(R"({"notify":"status","data":{"value":4}})", 1050), "qq paused");
    auto qp = qq.current();
    expect(qp && !qp->playing && qp->hasProgress && qp->position == 45., "qq pause keeps progress");
    expect(
        qq.acceptMessage(R"({"notify":"song","data":{"title":"Next","singer":"Artist2","album":"B","id":999}})", 1060),
        "qq song switch");
    auto qn = qq.current();
    expect(qn && qn->title == L"Next" && !qn->hasProgress && qn->lyric.empty() && qn->songId == L"qqid:999",
           "qq switch resets progress and lyric");
    expect(OnlineLyrics::urlEncodeUtf8(L"A B+测试") == L"A%20B%2B%E6%B5%8B%E8%AF%95", "online lyrics url encode");
    Lyrics mergedLrc;
    mergedLrc.parse(OnlineLyrics::mergeTranslatedLrc("[00:05.00]Hello world", "[00:05.00]你好世界"));
    auto mergedCue = mergedLrc.at(6.0);
    expect(mergedCue.text == L"Hello world" && mergedCue.translation == L"你好世界", "merged online translation lrc");
    std::string wsPath;
    expect(NeteaseCdp::validWebSocketPath("ws://127.0.0.1:9223/devtools/page/ABC-123", 9223, wsPath) &&
               wsPath == "/devtools/page/ABC-123",
           "cdp valid ws path");
    expect(!NeteaseCdp::validWebSocketPath("ws://192.168.1.2:9223/devtools/page/ABC", 9223, wsPath),
           "cdp rejected remote host");
    expect(NeteaseCdp::validSongId(L"2680959706") && !NeteaseCdp::validSongId(L"abc"), "cdp song id validation");
    expect(!favoriteNeteaseTrack(L"Afterglow", L"Spotify", false).success, "non-netease favorite rejected");
    auto policy = Object::Parse(
        LR"({"NotificationWhitelistEnabled":true,"NotificationBlacklistEnabled":true,"NotificationAllowedApps":["Example","Blocked"],"NotificationBlockedApps":["blocked"]})");
    expect(Notifications::allows(policy, L"example", L"Test"), "allowed source lost");
    expect(!Notifications::allows(policy, L"app", L"Blocked"), "blocked source shown");
    expect(!Notifications::allows(policy, L"example2", L"Test"), "partial source match");
    auto imPolicy = Object::Parse(
        LR"({"NotificationWhitelistEnabled":false,"NotificationBlacklistEnabled":false,"WeChatMessageHintsEnabled":false,"FeishuMessageHintsEnabled":true})");
    expect(!Notifications::allows(imPolicy, L"Tencent.WeChat", L"微信"), "wechat toggle ignored");
    expect(Notifications::allows(imPolicy, L"Lark.Feishu", L"飞书"), "feishu toggle blocked");
    {
        auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-inbox-test-");
        struct Cleanup {
            Path path;
            ~Cleanup() {
                std::error_code ec;
                std::filesystem::remove_all(path, ec);
            }
        } cleanup{root};
        Notifications inbox;
        inbox.load(root, 7);
        Tasks clock;
        clock.today = L"2026-12-18";
        clock.now = L"19:30";
        Activity a1, a2, a3;
        a1.card = a2.card = a3.card = Card::notice;
        a1.id = L"WeChat";
        a1.title = L"微信";
        a1.detail = L"第一条未读";
        a2.id = L"Feishu";
        a2.title = L"飞书";
        a2.detail = L"第二条未读";
        a3.id = L"Mail";
        a3.title = L"邮件";
        a3.detail = L"已读通知";
        auto id1 = inbox.record(L"notice", a1, clock, true);
        auto id2 = inbox.record(L"notice", a2, clock, true);
        auto id3 = inbox.record(L"notice", a3, clock, false);
        expect(!id1.empty() && !id2.empty() && !id3.empty() && inbox.unreadCount() == 2,
               "unread notification count after record");
        Notifications reloaded;
        reloaded.load(root, 7);
        expect(reloaded.unreadCount() == 2, "unread count survives restart");
        expect(reloaded.markRead(id1) && reloaded.unreadCount() == 1, "markRead decrements unread count");
        expect(reloaded.dismiss(id2) && reloaded.unreadCount() == 0 && reloaded.list().Size() == 2,
               "dismiss removes entry and updates unread count");
        auto id4 = reloaded.record(L"notice", a1, clock, true);
        expect(!id4.empty() && reloaded.unreadCount() == 1 && reloaded.markAllRead() && reloaded.unreadCount() == 0,
               "markAllRead resets unread count");
        auto markBox = ActivityLayout::inboxMarkAllBox(404.f);
        auto footBox = ActivityLayout::inboxFooterBox(404.f, 168.f);
        expect(ActivityLayout::hit(Card::inbox, 404.f, 168.f, markBox.left + 2.f, markBox.top + 2.f, false) ==
                   Control::inboxMarkAllRead,
               "inbox mark-all-read hit");
        expect(ActivityLayout::hit(Card::inbox, 404.f, 168.f, footBox.left + 2.f, footBox.top + 2.f, false) ==
                   Control::inboxSettings,
               "inbox footer settings hit");
    }
    Notifications hub;
    Tasks clock;
    clock.today = L"2028-02-29";
    clock.now = L"12:00";
    Activity card;
    for (int index = 0; index < 205; ++index) {
        card.title = std::to_wstring(index);
        hub.record(L"todo", card, clock);
    }
    auto stored = hub.list();
    expect(stored.Size() == 200 && field(stored.GetObjectAt(199), L"title") == L"5" &&
               field(stored.GetObjectAt(0), L"title") == L"204",
           "history order and limit");
    hub.history.items.GetObjectAt(0).SetNamedValue(L"t", num(0));
    hub.prune(1);
    expect(hub.list().Size() == 199, "expiry");
    hub.queue.push_back(card);
    hub.stop();
    expect(hub.queue.empty() && !hub.status().GetNamedBoolean(L"listening"), "notification stop");
}

static void checkMotion() {
    Motion options;
    options.curve = {0., 0., 1., 1.};
    Spring width{250};
    expect(width.step(404, 0.24, true, options) && std::abs(width.position - 327) < 1e-4, "linear curve midpoint");
    expect(!width.step(404, 0.24, true, options) && width.position == 404, "linear curve end");
    options.curve.reset();
    for (int frame = 0; frame < 180; ++frame)
        width.step(250, 1. / 120, false, options);
    expect(width.position == 250 && !width.velocity, "spring settle");
}

static void checkAbi() {
    struct Buffer {
        uint8_t* ptr;
        size_t len;
    };
    using Call = Buffer(__cdecl*)(const uint8_t*, size_t);
    using Free = void(__cdecl*)(Buffer);
    wchar_t path[32768]{};
    GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    auto file = Path(path).parent_path() / L"dotisle_core.dll";
    auto library =
        LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    expect(library != nullptr, "module load failed");
    auto call = std::bit_cast<Call>(GetProcAddress(library, "dotisle_service_call"));
    auto release = std::bit_cast<Free>(GetProcAddress(library, "dotisle_service_free"));
    expect(call && release, "service exports missing");
    auto invoke = [&](std::string_view line) {
        auto bytes = call(reinterpret_cast<const uint8_t*>(line.data()), line.size());
        std::string json(reinterpret_cast<char*>(bytes.ptr), bytes.len);
        release(bytes);
        return Object::Parse(winrt::to_hstring(json));
    };
    auto meta = invoke(R"({"method":"describe"})").GetNamedObject(L"value");
    expect(field(meta, L"id") == L"core" && meta.GetNamedNumber(L"abi") == 1, "wrong module");
    expect(invoke(R"({"method":"health"})").GetNamedObject(L"value").GetNamedBoolean(L"success"), "health");
    expect(!invoke("{").GetNamedBoolean(L"ok"), "malformed service request");
    FreeLibrary(library);
}

static void checkTaskbar() {
    TaskbarProbe centered{nullptr, RECT{0, 1032, 1920, 1080}, RECT{1680, 1032, 1920, 1080}, true};
    auto p1 = computeDockPlacement(centered, L"Auto", 18., 560., 340., 400., 1.0);
    expect(p1.winBottom == 1080 && p1.taskbarHeightDp == 48., "taskbar auto centered baseline");
    expect(p1.winX + p1.cardCenterDp - 200. >= 7.5 && p1.capsuleCenterDp < 240.,
           "taskbar centered docks left without clipping");

    TaskbarProbe leftAlign{nullptr, RECT{0, 1032, 1920, 1080}, RECT{1650, 1032, 1920, 1080}, false};
    auto p2 = computeDockPlacement(leftAlign, L"Auto", 18., 560., 340., 400., 1.0);
    expect(p2.winX + p2.capsuleCenterDp + 170. < 1650., "taskbar left-aligned docks beside tray");
    expect(p2.winX + p2.cardCenterDp + 200. <= 1920., "taskbar card stays inside monitor");

    auto left = computeDockPlacement(centered, L"Free", 0., 560., 340., 400., 1.0);
    auto mid = computeDockPlacement(centered, L"Free", 50., 560., 340., 400., 1.0);
    auto right = computeDockPlacement(centered, L"Free", 100., 560., 340., 400., 1.0);
    expect(left.winX + left.capsuleCenterDp < mid.winX + mid.capsuleCenterDp &&
               mid.winX + mid.capsuleCenterDp < right.winX + right.capsuleCenterDp,
           "taskbar free mode monotonic");

    RECT monitor{-1920, 0, 0, 1080};
    expect(revealStrip(RECT{-1920, -46, 0, 2}, monitor), "top reveal strip");
    expect(revealStrip(RECT{-1920, 1078, 0, 1126}, monitor), "bottom reveal strip");
    expect(!revealStrip(RECT{-1920, 0, 0, 48}, monitor), "visible top taskbar");
    expect(topDock(RECT{-1920, 0, 0, 48}, monitor), "top dock detected");
    expect(!topDock(RECT{-1920, 1032, 0, 1080}, monitor), "bottom dock detected");
    expect(fullscreenFrame(RECT{-1921, 0, 0, 1080}, monitor, false), "borderless fullscreen");
    expect(!fullscreenFrame(monitor, monitor, true), "maximized captioned window is not fullscreen");

    auto gBottom = computeTaskbarGeometry(p1, false, 640.f);
    expect(gBottom.capsule.width == 640.f && gBottom.card.top + gBottom.card.height < gBottom.capsule.top,
           "bottom taskbar expands upward at 640dp");
    auto gTop = computeTaskbarGeometry(p1, true, 640.f);
    expect(gTop.capsule.width == 640.f && gTop.card.top > gTop.capsule.top + gTop.capsule.height,
           "top taskbar expands downward at 640dp");

    auto btns = taskbarWidgetButtons(Box{12.f, 200.f, 256.f, 38.f});
    for (size_t i = 0; i < btns.size(); ++i) {
        const auto& b = btns[i].second;
        expect(b.left >= 12.f && b.left + b.width <= 268.f && b.top >= 200.f && b.top + b.height <= 238.f,
               "taskbar widget button bounds");
        if (i + 1 < btns.size()) expect(b.left + b.width <= btns[i + 1].second.left, "taskbar widget buttons disjoint");
    }
}

static void checkDisplayLinks() {
    auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-link-test-");
    struct Cleanup {
        Path path;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{root};
    auto folder = root / L"demo-folder";
    std::filesystem::create_directories(folder);
    auto writeFile = [](const Path& p) {
        std::ofstream out(p, std::ios::binary);
        out << "test";
    };
    auto safeTxt = folder / L"readme.txt";
    auto safePdf = folder / L"report.pdf";
    writeFile(safeTxt);
    writeFile(safePdf);

    // Web and mail URLs
    for (auto validUrl : {L"https://example.com/build", L"http://localhost:8080/status", L"mailto:dev@example.com"}) {
        auto info = classifyDisplayLink(validUrl);
        expect(info.kind == DisplayLinkKind::WebUrl && displayLinkValid(validUrl), "safe external URL should pass");
    }

    // Existing directory and allowed non-executable files
    expect(classifyDisplayLink(folder.wstring()).kind == DisplayLinkKind::LocalDirectory,
           "existing directory should classify as LocalDirectory");
    expect(classifyDisplayLink(safeTxt.wstring()).kind == DisplayLinkKind::LocalFile,
           "allowed .txt file should classify as LocalFile");
    expect(classifyDisplayLink(safePdf.wstring()).kind == DisplayLinkKind::LocalFile,
           "allowed .pdf file should classify as LocalFile");

    // Blocked executable and script extensions (even when files exist on disk)
    for (auto ext : {L".exe", L".bat", L".cmd", L".com", L".ps1", L".vbs", L".hta", L".lnk", L".scr", L".msi", L".js",
                     L".wsf", L".msc", L".cpl", L".reg"}) {
        auto badFile = folder / (Text(L"payload") + ext);
        writeFile(badFile);
        expect(!displayLinkValid(badFile.wstring()), "executable/script local file must be rejected");
        expect(classifyDisplayLink(badFile.wstring()).kind == DisplayLinkKind::Invalid,
               "executable/script must classify as Invalid");
    }

    // Alternate data streams, traversal, non-letter drive prefixes, UNC paths, and control characters
    auto adsPath = safeTxt.wstring() + L":evil";
    auto traversalPath = folder.wstring() + L"\\..\\demo-folder\\readme.txt";
    for (auto rejected : {adsPath.c_str(), traversalPath.c_str(), L"1:\\Windows\\System32", L"\\\\server\\share\\dir",
                          L"//server/share/dir", L"\\\\?\\UNC\\server\\share\\dir", L"\\\\.\\PhysicalDrive0",
                          L"https://example.com\n", L"https://", L"mailto:"}) {
        expect(!displayLinkValid(rejected), "unsafe link syntax must be rejected");
    }
    expect(classifyDisplayLink(L"").kind == DisplayLinkKind::Empty, "empty display link must remain Empty");
    expect(path_security::isSafeCanonicalWindowsPath(L"C:\\Users\\DotIsle\\readme.txt"),
           "valid canonical drive path accepted");
    expect(path_security::isSafeCanonicalWindowsPath(L"\\\\?\\C:\\Users\\DotIsle\\readme.txt"),
           "valid extended canonical drive path accepted");
    expect(!path_security::isSafeCanonicalWindowsPath(L"\\\\?\\UNC\\server\\share\\file.txt"),
           "extended UNC canonical path rejected");
    expect(!path_security::isSafeCanonicalWindowsPath(L"\\\\server\\share\\file.txt"), "UNC canonical path rejected");
    expect(!path_security::isSafeCanonicalWindowsPath(L"//server/share/file.txt"),
           "forward-slash UNC canonical path rejected");
    expect(!path_security::isSafeCanonicalWindowsPath(L"C:\\Users\\DotIsle\\file.txt:ads"),
           "ADS canonical path rejected");
#ifdef _WIN32
    expect(path_security::normalizeCanonicalOutput(L"\\\\?\\C:\\Users\\DotIsle") == L"C:\\Users\\DotIsle",
           "extended drive prefix stripped on Windows");
#endif

    // Extensions::display integration & TOCTOU re-validation when folder is deleted after apiDisplaySet
    Extensions extensions;
    auto trySet = [&](const Text& id, const Text& link) {
        Object args, reply;
        args.SetNamedValue(L"id", str(id));
        args.SetNamedValue(L"title", str(L"Build"));
        args.SetNamedValue(L"link", str(link));
        extensions.display(L"apiDisplaySet", args, reply);
    };
    trySet(L"link.web", L"https://github.com/Heiamer/DotIsle");
    expect(extensions.displayLink(L"link.web") == L"https://github.com/Heiamer/DotIsle", "stored web link");
    trySet(L"link.dir", folder.wstring());
    expect(extensions.displayLink(L"link.dir") == folder.wstring(), "stored directory link");
    try {
        trySet(L"link.bad", (folder / L"payload.exe").wstring());
        throw std::runtime_error("apiDisplaySet accepted executable link");
    } catch (const wchar_t*) {}

    // Simulate TOCTOU: remove directory after apiDisplaySet, then re-validate before apiDisplayOpen
    std::filesystem::remove_all(folder);
    expect(classifyDisplayLink(extensions.displayLink(L"link.dir")).kind == DisplayLinkKind::Invalid,
           "deleted directory must fail TOCTOU re-validation");

    // Destination hints
    expect(displayLinkHint(L"https://github.com/Heiamer/DotIsle") == L"github.com", "https host hint");
    expect(displayLinkHint(L"http://user:pass@localhost:8080/a") == L"localhost:8080",
           "http authority strips credentials");
    expect(displayLinkHint(L"mailto:dev@example.com?subject=hi") == L"dev@example.com", "mailto recipient hint");
    expect(displayLinkHint(L"C:\\Projects\\demo\\") == L"demo", "folder name hint");
    expect(displayLinkHint(L"C:\\") == L"C:\\", "drive root hint");
}

static void checkPluginButtons() {
    auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-button-test-");
    struct Cleanup {
        Path path;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{root};
    auto plugin = root / L"demo";
    saveJson(plugin / L"manifest.json",
             Object::Parse(LR"({"apiVersion":1,"id":"example.buttons","name":"Buttons","version":"1","views":{"island":[
        {"kind":"button","id":"start","label":"Start","action":{"type":"command","command":"timerCreate","value":{"duration":120}}},
        {"kind":"button","id":"refresh","label":"Refresh","enabledBind":"ready","action":{"type":"event"}}
    ]}})"));
    saveJson(plugin / L"state.json", Object::Parse(LR"({"ready":true})"));
    Extensions extensions;
    extensions.load(root);
    Object args, reply;
    args.SetNamedValue(L"path", str(plugin.wstring()));
    extensions.change(L"pluginInstall", args, reply);
    expect(field(reply, L"pluginId") == L"example.buttons", "plugin button install");
    Activity card;
    expect(extensions.present(L"plugin:example.buttons", card) && card.buttons.size() == 2, "plugin button display");
    auto box = extensionButtonBox(404, 168, 0, 2);
    auto hit = ActivityLayout::hit(card, 404, 168, box.left + 1, box.top + 1);
    expect(hit == Control::extensionFirst && pluginActionKey(card, hit) == L"example.buttons/start",
           "native button hit");
    auto action = extensions.action(L"example.buttons", L"island", L"start");
    expect(field(action, L"command") == L"timerCreate", "plugin action lookup");
    extensions.recordAction(L"example.buttons", L"island", L"refresh", nil());
    Object snapshot;
    extensions.snapshot(snapshot);
    expect(snapshot.GetNamedArray(L"pluginActions").Size() == 1, "plugin event delivery");
    saveJson(plugin / L"state.json", Object::Parse(LR"({"ready":false})"));
    const auto baseNow = GetTickCount64();
    expect(extensions.refresh(baseNow), "plugin button conditional refresh");
    const auto readsAfterChange = extensions.readCount();
    expect(!extensions.refresh(baseNow + 2000), "unchanged plugin should not report change");
    expect(!extensions.refresh(baseNow + 4000), "unchanged plugin should stay idle");
    expect(extensions.readCount() == readsAfterChange, "unchanged plugin must skip file reads and parsing");
    Activity disabled;
    extensions.present(L"plugin:example.buttons", disabled);
    box = extensionButtonBox(404, 168, 1, 2);
    expect(ActivityLayout::hit(disabled, 404, 168, box.left + 1, box.top + 1) == Control::none,
           "disabled button never activates");
}

static void checkSmartDefaultsAndUpgradePreservation() {
    auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-defaults-test-");
    struct Cleanup {
        Path path;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{root};
    std::filesystem::create_directories(root);
    SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", L"1");
    struct EnvReset {
        ~EnvReset() { SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", nullptr); }
    } envReset;
    auto host =
        CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "defaults test host");
    struct HostCleanup {
        HWND hwnd;
        ~HostCleanup() { DestroyWindow(hwnd); }
    } hostCleanup{host};

    // 1. Fresh install: IslandKeepVisibleEnabled defaults to false (auto-hide when idle), no idle satellite pill,
    //    BrowserMediaEnabled enabled, IgnoredSources empty.
    {
        Settings server;
        server.name = L"LyricIsland.Settings.test.cpp.defaults";
        server.data = root / L"fresh";
        server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        Model model(server, host);
        Object state;
        model.snapshot(state);
        auto cfg = state.GetNamedObject(L"settings");
        expect(!cfg.GetNamedBoolean(L"IslandKeepVisibleEnabled", true),
               "fresh install defaults to active-only (not persistent when idle)");
        expect(cfg.GetNamedBoolean(L"IslandResidentShowTime", false), "fresh install keeps resident time option ready");
        expect(cfg.GetNamedBoolean(L"BrowserMediaEnabled", false), "fresh install enables browser media");
        expect(cfg.GetNamedArray(L"IgnoredSources").Size() == 0, "fresh install does not ignore Browser");
        auto geom = state.GetNamedObject(L"islandGeometry");
        expect(!geom.GetNamedBoolean(L"satellite", true), "fresh install idle state never shows empty satellite pill");
        auto comps = state.GetNamedArray(L"components");
        for (unsigned i = 0; i < comps.Size(); ++i) {
            const auto cid = comps.GetStringAt(i);
            expect(cid != L"clipboard", "fresh install idle state does not push passive clipboard component");
            expect(cid != L"resident", "fresh install idle state does not push resident component");
        }
        auto policy = server.mediaPolicy.load();
        expect(policy && policy->browser && policy->allows(L"chrome.exe", {}) && policy->allows(L"msedge.exe", {}) &&
                   policy->allows(L"firefox.exe", {}),
               "fresh install allows browser media");
    }

    // 2. Existing settings.json: custom visibility (true or false) and browser media choices are preserved on upgrade.
    {
        auto upgradeDir = root / L"upgrade";
        std::filesystem::create_directories(upgradeDir);
        saveJson(upgradeDir / L"settings.json", Object::Parse(LR"({
            "IslandKeepVisibleEnabled":true,
            "BrowserMediaEnabled":false,
            "IgnoredSources":["Browser"]
        })"));
        Settings server;
        server.name = L"LyricIsland.Settings.test.cpp.upgrade";
        server.data = upgradeDir;
        server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        Model model(server, host);
        Object state;
        model.snapshot(state);
        auto cfg = state.GetNamedObject(L"settings");
        expect(cfg.GetNamedBoolean(L"IslandKeepVisibleEnabled", false),
               "upgrade preserves explicit IslandKeepVisibleEnabled=true");
        expect(!cfg.GetNamedBoolean(L"BrowserMediaEnabled", true), "upgrade preserves BrowserMediaEnabled=false");
        auto ignored = cfg.GetNamedArray(L"IgnoredSources");
        expect(ignored.Size() == 1 && ignored.GetStringAt(0) == L"Browser", "upgrade preserves IgnoredSources Browser");
        auto policy = server.mediaPolicy.load();
        expect(policy && !policy->browser && !policy->allows(L"chrome.exe", {}), "upgrade preserves browser exclusion");
    }
}

static void checkClipboardLifecycleAndSatellites() {
    auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-clipboard-sat-test-");
    struct Cleanup {
        Path path;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{root};
    std::filesystem::create_directories(root);
    SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", L"1");
    struct EnvReset {
        ~EnvReset() { SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", nullptr); }
    } envReset;
    auto host =
        CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "clipboard satellite test host");
    struct HostCleanup {
        HWND hwnd;
        ~HostCleanup() { DestroyWindow(hwnd); }
    } hostCleanup{host};

    Settings server;
    server.name = L"LyricIsland.Settings.test.cpp.clipboard_sat";
    server.data = root / L"fresh";
    server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));

    // 1. Fresh default idle state: no active media -> no Card::clipboard, no phantom CPU/0 satellite,
    //    residentShowSystem is false, and background clipboard capture remains enabled.
    auto idleLive = std::make_shared<Playback>();
    idleLive->ready = true;
    server.live.store(idleLive);
    Model model(server, host);
    {
        auto act = server.activity.load();
        expect(act != nullptr, "initial activity published");
        expect(act->card != Card::clipboard, "fresh idle state must not select Card::clipboard");
        expect(act->secondary.empty(), "fresh idle state must not emit phantom secondary satellite");
        expect(!act->hasSatellite(), "fresh idle state hasSatellite() must be false");
        expect(!act->residentShowSystem, "fresh default residentShowSystem must be false");
        expect(server.clipboardCaptureEnabled.load(), "background clipboard capture remains enabled by default");
    }

    // 2. Active music playback with empty clipboard -> Card::music, no phantom 0/CPU satellite.
    auto playingLive = std::make_shared<Playback>();
    playingLive->ready = true;
    playingLive->playing = true;
    playingLive->key = L"track:demo-1";
    playingLive->title = L"Night Drive";
    playingLive->artist = L"DotIsle";
    server.live.store(playingLive);
    server.send(L"refresh");
    model.input();
    {
        auto act = server.activity.load();
        expect(act && act->card == Card::music, "active playback shows Card::music");
        expect(act->secondary.empty(), "music + empty clipboard must not emit phantom satellite");
        expect(!act->hasSatellite(), "music + empty clipboard hasSatellite() must be false");
    }

    // 3. Active music playback with populated clipboard history -> still no phantom clipboard satellite.
    {
        CapturedClipboard cap{};
        cap.valid = true;
        cap.kind = ClipboardKind::text;
        cap.text = L"copied snippet from user";
        cap.timestampMs = 1700000000000ULL;
        cap.timeLabel = L"10:00";
        std::scoped_lock lock(server.clipboardLock);
        server.clipboardCaptured.push_back(std::move(cap));
    }
    server.send(L"clipboardCaptured");
    model.input();
    {
        Object clipResp;
        model.dispatch(L"getClipboardState", Object{}, clipResp);
        expect(clipResp.GetNamedObject(L"clipboard").GetNamedNumber(L"totalCount", 0) >= 1.0,
               "background clipboard capture recorded item");
        auto act = server.activity.load();
        expect(act && act->card == Card::music, "music remains primary card after background copy");
        expect(act->secondary.empty(), "music + populated clipboard must not emit phantom satellite");
        expect(!act->hasSatellite(), "music + populated clipboard hasSatellite() must be false");
    }

    // 4. Explicit clipboardSummon activates Card::clipboard at tier 2; collapsing clears selected & removes clipboard.
    {
        Object summonResp;
        model.dispatch(L"clipboardSummon", Object{}, summonResp);
        auto act = server.activity.load();
        expect(act && act->card == Card::clipboard, "clipboardSummon activates Card::clipboard");
        expect(server.tier.load() == 2u, "clipboardSummon expands island to tier 2");

        // Collapse via command clears selected and removes L"clipboard" from components.
        Object collapseResp;
        model.dispatch(L"collapse", Object{}, collapseResp);
        Object state;
        model.snapshot(state);
        auto comps = state.GetNamedArray(L"components");
        for (unsigned i = 0; i < comps.Size(); ++i) {
            expect(comps.GetStringAt(i) != L"clipboard", "collapse must remove L\"clipboard\" from components");
        }
        auto afterCollapse = server.activity.load();
        expect(afterCollapse && afterCollapse->card == Card::music, "collapse returns from clipboard to active music");

        // Summon again, then simulate host collapsing tier to 0 + refresh -> clipboard cleaned up.
        model.dispatch(L"clipboardSummon", Object{}, summonResp);
        expect(server.activity.load()->card == Card::clipboard, "second clipboardSummon activates Card::clipboard");
        server.tier = 0;
        server.send(L"refresh");
        model.input();
        auto afterTierZero = server.activity.load();
        expect(afterTierZero && afterTierZero->card == Card::music,
               "host tier=0 refresh clears clipboard selection cleanly");
    }

    // 5. Active music + running timer -> real dual satellite is preserved.
    {
        Object timerResp;
        model.dispatch(L"timerCreate", Object::Parse(LR"({"mode":"countdown","duration":180})"), timerResp);
        const auto timerId = L"timer:" + field(timerResp, L"id");
        auto act = server.activity.load();
        expect(act && act->card == Card::timer, "timerCreate selects new timer");
        expect(act->secondary == L"music", "timer + active music exposes music as secondary satellite");
        expect(act->hasSatellite(), "timer + active music hasSatellite() must be true");

        // Switch primary back to music via cycle/select? Use server.tier = 0 and check timer satellite when music selected.
        Object state;
        model.snapshot(state);
        auto comps = state.GetNamedArray(L"components");
        bool hasTimer = false;
        for (unsigned i = 0; i < comps.Size(); ++i) {
            if (comps.GetStringAt(i) == timerId) hasTimer = true;
        }
        expect(hasTimer, "running timer remains in components");
    }
}

static void checkTelemetryWorker() {
    // 1. Verify background worker reacts to devicesChanged without 3s timer and signals wakeup only on change
    {
        UniqueHandle stopEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        UniqueHandle notifyEvent(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        std::atomic<int> scans{0};
        std::atomic<bool> addDevice{false};
        TelemetryConfig cfg;
        cfg.production = true;
        cfg.devices.active = true;
        cfg.devices.remindersEnabled = true;
        cfg.devices.disconnectEnabled = true;
        cfg.devices.kinds.fill(true);

        TelemetryWorker::Hooks hooks;
        hooks.deviceScanner = [&](Devices& out) {
            ++scans;
            out.emplace(L"audio:base", DeviceEntry{DeviceKind::headphones, L"Headset"});
            if (addDevice.load()) out.emplace(L"usb:new", DeviceEntry{DeviceKind::usb, L"Drive"});
            return true;
        };

        TelemetryWorker worker;
        worker.start(nullptr, stopEvent.get(), notifyEvent.get(), cfg, std::move(hooks));
        expect(WaitForSingleObject(notifyEvent.get(), 2000) == WAIT_OBJECT_0, "initial telemetry snapshot wakeup");
        expect(scans.load() == 1, "worker ran exactly one startup device scan");
        expect(worker.snapshot()->deviceMonitoring, "worker reported active device monitoring");

        addDevice.store(true);
        worker.notifyDevicesChanged();
        expect(WaitForSingleObject(notifyEvent.get(), 2000) == WAIT_OBJECT_0, "devicesChanged debounced wakeup");
        expect(scans.load() == 2, "devicesChanged triggered exactly one rescan");
        auto events = worker.drainEvents();
        expect(events.deviceAlerts.size() == 1 && events.deviceAlerts.front().device == DeviceKind::usb,
               "device arrival alert delivered");
        worker.stop();
    }

    // 2. Verify clean shutdown within 1 second when server.stop is signaled during an active poll cycle
    {
        UniqueHandle stopEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        UniqueHandle notifyEvent(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        UniqueHandle pollStarted(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        TelemetryConfig cfg;
        cfg.production = true;
        cfg.sampleBatteries = true;
        cfg.batteryIntervalMs = 1000;

        TelemetryWorker::Hooks hooks;
        hooks.batterySampler = [&]() {
            SetEvent(pollStarted.get());
            Sleep(150);
            return std::vector<WirelessBattery>{{L"bt-1", L"Buds", 85}};
        };

        TelemetryWorker worker;
        worker.start(nullptr, stopEvent.get(), notifyEvent.get(), cfg, std::move(hooks));
        expect(WaitForSingleObject(pollStarted.get(), 2000) == WAIT_OBJECT_0, "active poll cycle started");
        const ULONGLONG t0 = GetTickCount64();
        SetEvent(stopEvent.get());
        worker.stop();
        const ULONGLONG elapsed = GetTickCount64() - t0;
        expect(elapsed < 1000, "telemetry worker must exit within 1 second on server.stop");
    }

    // 3. Verify repeated requestMetricsRefresh wakes the worker immediately after prior demand expires
    {
        UniqueHandle stopEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        UniqueHandle notifyEvent(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        TelemetryConfig cfg;
        cfg.production = true;

        TelemetryWorker worker;
        worker.start(nullptr, stopEvent.get(), notifyEvent.get(), cfg);
        expect(WaitForSingleObject(notifyEvent.get(), 2000) == WAIT_OBJECT_0,
               "initial telemetry snapshot wakeup for refresh test");
        Sleep(40);
        const uint64_t baselineWakes = worker.wakeCountForTest();

        // First demand window (60ms) must wake the parked worker immediately
        worker.requestMetricsRefresh(60);
        bool wokeFirst = false;
        for (int i = 0; i < 40; ++i) {
            if (worker.wakeCountForTest() > baselineWakes) {
                wokeFirst = true;
                break;
            }
            Sleep(10);
        }
        expect(wokeFirst, "first requestMetricsRefresh must wake parked telemetry worker");

        // Wait for the 60ms demand window to expire and worker to settle back to sleep
        Sleep(140);
        const uint64_t afterFirstExpiry = worker.wakeCountForTest();

        // Second demand after expiry must ALSO wake the worker immediately (regression for metricsDemandUntil == 0 bug)
        worker.requestMetricsRefresh(60);
        bool wokeSecond = false;
        for (int i = 0; i < 40; ++i) {
            if (worker.wakeCountForTest() > afterFirstExpiry) {
                wokeSecond = true;
                break;
            }
            Sleep(10);
        }
        expect(wokeSecond, "expired requestMetricsRefresh must wake telemetry worker again");
        worker.stop();
    }

    // 4. Verify Model::buildTelemetryConfig gates taskbar/widget/audio/battery polling on lock and fullscreen
    {
        auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-telemetry-gate-test-");
        struct Cleanup {
            Path path;
            ~Cleanup() {
                std::error_code ec;
                std::filesystem::remove_all(path, ec);
            }
        } cleanup{root};
        std::filesystem::create_directories(root);
        SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", L"1");
        struct EnvReset {
            ~EnvReset() { SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", nullptr); }
        } envReset;

        auto host = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr),
                                    nullptr);
        expect(host != nullptr, "telemetry gate test host");
        struct HostCleanup {
            HWND hwnd;
            ~HostCleanup() { DestroyWindow(hwnd); }
        } hostCleanup{host};

        auto dataDir = root / L"fresh";
        std::filesystem::create_directories(dataDir);
        saveJson(dataDir / L"settings.json", Object::Parse(LR"({
            "dockMode":"Taskbar",
            "IslandResidentShowSystem":true,
            "IslandResidentShowDevices":true
        })"));

        Settings server;
        server.name = L"LyricIsland.Settings.test.cpp.telemetry_gate";
        server.data = dataDir;
        server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        server.osdEnabled = true;

        Model model(server, host);
        model.setDesktopTelemetryFlagsForTest(true, true, true, true);

        // Unlocked & non-fullscreen: desktop widget metrics & audio are active
        server.locked = false;
        server.fullscreen = false;
        const auto visibleCfg = model.buildTelemetryConfigForTest();
        expect(visibleCfg.sampleMetrics && visibleCfg.collectGpu && visibleCfg.collectNet && visibleCfg.collectDisk &&
                   visibleCfg.collectAudio,
               "unlocked desktop must enable widget telemetry flags");

        // Locked: all surface-dependent telemetry flags must be gated off
        server.locked = true;
        const auto lockedCfg = model.buildTelemetryConfigForTest();
        expect(!lockedCfg.taskbarOrSide && !lockedCfg.sampleMetrics && !lockedCfg.collectGpu && !lockedCfg.collectNet &&
                   !lockedCfg.collectDisk && !lockedCfg.collectAudio && !lockedCfg.sampleBatteries &&
                   !lockedCfg.pollSystemState,
               "locked screen must gate off all surface-dependent telemetry polling");

        // Fullscreen: all surface-dependent telemetry flags must be gated off
        server.locked = false;
        server.fullscreen = true;
        const auto fullCfg = model.buildTelemetryConfigForTest();
        expect(!fullCfg.taskbarOrSide && !fullCfg.sampleMetrics && !fullCfg.collectGpu && !fullCfg.collectNet &&
                   !fullCfg.collectDisk && !fullCfg.collectAudio && !fullCfg.sampleBatteries &&
                   !fullCfg.pollSystemState,
               "fullscreen mode must gate off all surface-dependent telemetry polling");
    }
}

static void checkAiQuotaSourceRemove() {
    const std::wstring validId = L"0123456789abcdef0123456789abcdef";
    const std::wstring missingId = L"fedcba9876543210fedcba9876543210";

    // 1. Direct validator checks
    expect(AiQuotaMonitor::isValidProfileId(validId), "valid 32-char lowercase hex profile id");
    expect(AiQuotaMonitor::isValidProfileId(missingId), "second valid 32-char lowercase hex profile id");
    for (std::wstring_view bad :
         {std::wstring_view{L""}, std::wstring_view{L"0123456789abcdef0123456789abcde"},
          std::wstring_view{L"0123456789abcdef0123456789abcdef0"},
          std::wstring_view{L"0123456789ABCDEF0123456789abcdef"},
          std::wstring_view{L"0123456789abcdef0123456789abcdeg"}, std::wstring_view{L"..\\mail-account"},
          std::wstring_view{L"../mail-account"}, std::wstring_view{L"C:\\tmp\\target"}}) {
        expect(!AiQuotaMonitor::isValidProfileId(bad), "invalid profile id must be rejected");
    }

    auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-aiquota-test-");
    struct Cleanup {
        Path rootDir;
        Path prevCwd;
        bool hadEnv = false;
        std::wstring prevEnv;
        ~Cleanup() {
            std::error_code ec;
            if (!prevCwd.empty()) std::filesystem::current_path(prevCwd, ec);
            SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", hadEnv ? prevEnv.c_str() : nullptr);
            std::filesystem::remove_all(rootDir, ec);
        }
    } cleanup{root, std::filesystem::current_path(), false, {}};
    if (auto existing = environment(L"DOTISLE_TEST_STORE"); !existing.empty()) {
        cleanup.hadEnv = true;
        cleanup.prevEnv = existing;
    }

    auto quotaDir = root / L"ai-quota";
    auto validDpapi = quotaDir / (validId + L".dpapi");
    auto siblingDpapi = quotaDir / (missingId + L".dpapi");
    auto mailDpapi = root / L"mail-account.dpapi";
    auto rootedBase = root / L"rooted-target";
    auto rootedDpapi = root / L"rooted-target.dpapi";
    saveJson(validDpapi, Object::Parse(LR"({"ok":true})"));
    saveJson(mailDpapi, Object::Parse(LR"({"secret":"mail"})"));
    saveJson(rootedDpapi, Object::Parse(LR"({"secret":"rooted"})"));

    // 2. Direct AiQuotaMonitor::removeSource guards
    {
        AiQuotaMonitor monitor;
        monitor.removeSource(L"..\\mail-account", root);
        monitor.removeSource(rootedBase.wstring(), root);
        monitor.removeSource(L"", root);
        monitor.removeSource(L"0123456789ABCDEF0123456789abcdef", root);
        expect(std::filesystem::exists(mailDpapi), "removeSource must not delete parent mail-account.dpapi");
        expect(std::filesystem::exists(rootedDpapi), "removeSource must not delete rooted .dpapi");
        expect(std::filesystem::exists(validDpapi), "removeSource with invalid id must not delete valid .dpapi");

        // Empty dataDir must not resolve relative ai-quota/<id>.dpapi against CWD
        std::error_code ec;
        std::filesystem::current_path(root, ec);
        expect(!ec, "switch cwd to temp root");
        monitor.removeSource(validId, Path{});
        expect(std::filesystem::exists(validDpapi), "removeSource with empty dataDir must not delete relative .dpapi");
        std::filesystem::current_path(cleanup.prevCwd, ec);

        // Removing a valid ID with no .dpapi file on disk succeeds cleanly
        monitor.removeSource(missingId, root);
        expect(!std::filesystem::exists(siblingDpapi), "missing sibling stays absent");

        // Removing a valid ID deletes only dataDir/ai-quota/<id>.dpapi
        monitor.removeSource(validId, root);
        expect(!std::filesystem::exists(validDpapi), "removeSource must delete matching valid .dpapi");
        expect(std::filesystem::exists(mailDpapi), "removeSource must leave mail-account.dpapi intact");
        expect(std::filesystem::exists(rootedDpapi), "removeSource must leave rooted .dpapi intact");
    }

    // 3. Model::dispatch aiQuotaSourceRemove end-to-end validation
    saveJson(validDpapi, Object::Parse(LR"({"ok":true})"));
    SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", L"1");
    Settings server;
    server.name = L"LyricIsland.Settings.test.cpp.aiquota";
    server.data = root.wstring();
    server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    auto host =
        CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "ai quota test host");
    struct HostGuard {
        HWND h;
        ~HostGuard() {
            if (h) DestroyWindow(h);
        }
    } hostGuard{host};

    {
        Model model(server, host);
        Object addPayload, addResp;
        addPayload.SetNamedValue(L"id", str(validId));
        addPayload.SetNamedValue(L"provider", str(L"deepseek"));
        addPayload.SetNamedValue(L"site", str(L""));
        addPayload.SetNamedValue(L"name", str(L"DeepSeek"));
        model.dispatch(L"aiQuotaSourceAdd", addPayload, addResp);
        expect(addResp.GetNamedObject(L"aiQuota").GetNamedArray(L"profiles").Size() == 1,
               "added valid ai quota source");

        const auto prevLang = i18n::languageSetting();
        i18n::setLanguage("zh-CN");
        for (const std::wstring& bad :
             {std::wstring{L"..\\mail-account"}, rootedBase.wstring(), std::wstring{L"C:\\tmp\\target"},
              std::wstring{L""}, std::wstring{L"not-a-valid-hex-id"},
              std::wstring{L"0123456789ABCDEF0123456789abcdef"}}) {
            Object badPayload, badResp;
            badPayload.SetNamedValue(L"id", str(bad));
            bool rejected = false;
            try {
                model.dispatch(L"aiQuotaSourceRemove", badPayload, badResp);
            } catch (const wchar_t* err) {
                rejected = std::wstring_view(err) == L"来源 ID 格式无效";
            }
            expect(rejected, "aiQuotaSourceRemove must reject invalid profile id");
        }
        i18n::setLanguage(prevLang);
        expect(std::filesystem::exists(mailDpapi), "invalid aiQuotaSourceRemove must leave mail-account.dpapi intact");
        expect(std::filesystem::exists(rootedDpapi), "invalid aiQuotaSourceRemove must leave rooted .dpapi intact");
        expect(std::filesystem::exists(validDpapi), "invalid aiQuotaSourceRemove must leave valid .dpapi intact");

        Object validPayload, validResp;
        validPayload.SetNamedValue(L"id", str(validId));
        model.dispatch(L"aiQuotaSourceRemove", validPayload, validResp);
        expect(validResp.GetNamedObject(L"aiQuota").GetNamedArray(L"profiles").Size() == 0,
               "valid aiQuotaSourceRemove removed profile");
        expect(!std::filesystem::exists(validDpapi), "valid aiQuotaSourceRemove deleted dataDir/ai-quota/<id>.dpapi");
        expect(std::filesystem::exists(mailDpapi), "valid aiQuotaSourceRemove kept mail-account.dpapi");
        expect(std::filesystem::exists(rootedDpapi), "valid aiQuotaSourceRemove kept rooted .dpapi");

        // Removing a valid ID with no .dpapi file on disk succeeds cleanly
        Object repeatResp;
        model.dispatch(L"aiQuotaSourceRemove", validPayload, repeatResp);
        expect(repeatResp.GetNamedObject(L"aiQuota").GetNamedArray(L"profiles").Size() == 0,
               "repeat remove of missing .dpapi succeeds");
    }

    // 4. Model::dispatch with empty directory must not delete relative ai-quota/<id>.dpapi
    saveJson(validDpapi, Object::Parse(LR"({"ok":true})"));
    SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", nullptr);
    Settings emptyDirServer;
    emptyDirServer.name = L"LyricIsland.Settings.test.aiquota.empty";
    emptyDirServer.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    emptyDirServer.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    {
        std::error_code ec;
        std::filesystem::current_path(root, ec);
        expect(!ec, "switch cwd for empty directory dispatch test");
        Model emptyModel(emptyDirServer, host);
        Object payload, resp;
        payload.SetNamedValue(L"id", str(validId));
        emptyModel.dispatch(L"aiQuotaSourceRemove", payload, resp);
        expect(std::filesystem::exists(validDpapi),
               "empty directory aiQuotaSourceRemove must not delete relative .dpapi");
        std::filesystem::current_path(cleanup.prevCwd, ec);
    }
}

static void writeTestDpapiCred(const Path& dataDir, const std::wstring& id, const std::wstring& provider,
                               const std::wstring& site, const std::wstring& token) {
    Object obj;
    obj.SetNamedValue(L"provider", str(provider));
    obj.SetNamedValue(L"site", str(site));
    obj.SetNamedValue(L"token", str(token));
    const std::string plain = wideToUtf8(std::wstring_view(obj.Stringify()));
    DATA_BLOB inBlob{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))};
    DATA_BLOB outBlob{};
    expect(CryptProtectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob) != FALSE,
           "CryptProtectData for ai quota test credential");
    std::error_code ec;
    std::filesystem::create_directories(dataDir / L"ai-quota", ec);
    std::ofstream f(dataDir / L"ai-quota" / (id + L".dpapi"), std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(outBlob.pbData), static_cast<std::streamsize>(outBlob.cbData));
    LocalFree(outBlob.pbData);
    expect(f.good(), "write test dpapi credential");
}

static void checkAiQuotaConcurrentPollingAndLifecycle() {
    auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-aiquota-conc-");
    struct Cleanup {
        Path rootDir;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(rootDir, ec);
        }
    } cleanup{root};

    const std::wstring id1 = L"11111111111111111111111111111111";
    const std::wstring id2 = L"22222222222222222222222222222222";
    const std::wstring id3 = L"33333333333333333333333333333333";
    const std::wstring id4 = L"44444444444444444444444444444444";

    writeTestDpapiCred(root, id1, L"deepseek", L"", L"tok-1");
    writeTestDpapiCred(root, id2, L"openrouter", L"", L"tok-2");
    writeTestDpapiCred(root, id3, L"kimi-platform", L"", L"tok-3");
    writeTestDpapiCred(root, id4, L"newapi", L"https://relay.example.com", L"tok-4");

    auto makeSettings = []() {
        Object s;
        s.SetNamedValue(L"enabled", flag(true));
        s.SetNamedValue(L"codex", flag(false));
        s.SetNamedValue(L"claude", flag(false));
        s.SetNamedValue(L"antigravity", flag(false));
        s.SetNamedValue(L"cursor", flag(false));
        return s;
    };
    auto makeProfile = [](const std::wstring& id, const std::wstring& provider, const std::wstring& site,
                          const std::wstring& name) {
        Object p;
        p.SetNamedValue(L"id", str(id));
        p.SetNamedValue(L"provider", str(provider));
        p.SetNamedValue(L"site", str(site));
        p.SetNamedValue(L"name", str(name));
        return p;
    };

    // 1. 4 providers each delaying 250ms + newapi subscription/usage overlap + shared WinHTTP session reuse
    {
        AiQuotaMonitor monitor;
        std::mutex mu;
        std::unordered_set<void*> sessionsSeen;
        std::atomic<int> relayInFlight{0};
        std::atomic<int> maxRelayInFlight{0};

        monitor.setHttpHookForTest([&](void* session, const std::wstring& url, const std::wstring& /*method*/,
                                       const std::vector<std::pair<std::wstring, std::wstring>>& /*headers*/,
                                       const std::string& /*body*/, bool /*ignoreSelfSigned*/,
                                       int /*timeoutMs*/) -> std::optional<std::string> {
            expect(session != nullptr, "shared WinHTTP session handle must be non-null");
            {
                std::lock_guard lock(mu);
                sessionsSeen.insert(session);
            }
            const bool isRelay = url.find(L"relay.example.com") != std::wstring::npos;
            if (isRelay) {
                const int cur = relayInFlight.fetch_add(1) + 1;
                int prev = maxRelayInFlight.load();
                while (cur > prev && !maxRelayInFlight.compare_exchange_weak(prev, cur)) {}
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            if (isRelay) relayInFlight.fetch_sub(1);

            if (url.find(L"deepseek") != std::wstring::npos) {
                return R"({"balance_infos":[{"currency":"USD","total_balance":"12.50"}]})";
            }
            if (url.find(L"openrouter") != std::wstring::npos) {
                return R"({"data":{"total_credits":20.0,"total_usage":5.0}})";
            }
            if (url.find(L"moonshot") != std::wstring::npos) {
                return R"({"data":{"available_balance":88.0}})";
            }
            if (url.find(L"/subscription") != std::wstring::npos) {
                return R"({"hard_limit_usd":50.0})";
            }
            if (url.find(L"/usage") != std::wstring::npos) {
                return R"({"total_usage":1000.0})";
            }
            return std::nullopt;
        });

        Array profiles;
        profiles.Append(makeProfile(id1, L"deepseek", L"", L"DeepSeek"));
        profiles.Append(makeProfile(id2, L"openrouter", L"", L"OpenRouter"));
        profiles.Append(makeProfile(id3, L"kimi-platform", L"", L"Kimi"));
        profiles.Append(makeProfile(id4, L"newapi", L"https://relay.example.com", L"Relay"));

        const auto settings = makeSettings();
        const auto t0 = std::chrono::steady_clock::now();
        monitor.triggerRefresh(settings, profiles, root, true);
        Object snap;
        for (int i = 0; i < 100; ++i) {
            snap = monitor.snapshot(settings, profiles, root);
            if (!snap.GetNamedBoolean(L"pending", true)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        expect(!snap.GetNamedBoolean(L"pending", true), "4-provider concurrent refresh must finish");
        expect(elapsedMs < 750, "4 providers at 250ms each must run in parallel (< 750ms vs >= 1000ms sequential)");
        expect(sessionsSeen.size() == 1, "all AI quota HTTP requests must reuse one shared WinHTTP session");
        expect(maxRelayInFlight.load() >= 2, "newapi subscription and usage requests must overlap concurrently");
        const auto readings = snap.GetNamedArray(L"readings");
        expect(readings.Size() == 4, "all 4 readings must be published");
        expect(std::wstring_view(readings.GetObjectAt(0).GetNamedString(L"id")) == id1 &&
                   std::wstring_view(readings.GetObjectAt(1).GetNamedString(L"id")) == id2 &&
                   std::wstring_view(readings.GetObjectAt(2).GetNamedString(L"id")) == id3 &&
                   std::wstring_view(readings.GetObjectAt(3).GetNamedString(L"id")) == id4,
               "readings must preserve deterministic configured slot ordering");
        monitor.stop();
    }

    // 2. Incremental publication (fast provider appears while slow provider is still pending) + removeSource race
    {
        AiQuotaMonitor monitor;
        std::atomic<bool> releaseSlow{false};
        monitor.setHttpHookForTest([&](void* /*session*/, const std::wstring& url, const std::wstring& /*method*/,
                                       const std::vector<std::pair<std::wstring, std::wstring>>& /*headers*/,
                                       const std::string& /*body*/, bool /*ignoreSelfSigned*/,
                                       int /*timeoutMs*/) -> std::optional<std::string> {
            if (url.find(L"deepseek") != std::wstring::npos) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                return R"({"balance_infos":[{"currency":"USD","total_balance":"9.99"}]})";
            }
            for (int i = 0; i < 100 && !releaseSlow.load(std::memory_order_acquire); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return R"({"data":{"total_credits":10.0,"total_usage":1.0}})";
        });

        Array profiles;
        profiles.Append(makeProfile(id1, L"deepseek", L"", L"Fast"));
        profiles.Append(makeProfile(id2, L"openrouter", L"", L"Slow"));
        const auto settings = makeSettings();
        monitor.triggerRefresh(settings, profiles, root, true);

        bool sawIncrementalFastWhilePending = false;
        for (int i = 0; i < 60; ++i) {
            auto snap = monitor.snapshot(settings, profiles, root);
            const bool isPending = snap.GetNamedBoolean(L"pending", false);
            const auto readings = snap.GetNamedArray(L"readings");
            if (isPending && readings.Size() == 1 &&
                std::wstring_view(readings.GetObjectAt(0).GetNamedString(L"id")) == id1) {
                sawIncrementalFastWhilePending = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        expect(sawIncrementalFastWhilePending,
               "fast provider reading must be exposed incrementally while slow provider keeps pending=true");

        // Remove the in-flight slow source before releasing it; it must NOT reappear when the cycle completes.
        monitor.removeSource(id2, root);
        releaseSlow.store(true, std::memory_order_release);

        Object finalSnap;
        for (int i = 0; i < 100; ++i) {
            finalSnap = monitor.snapshot(settings, profiles, root);
            if (!finalSnap.GetNamedBoolean(L"pending", true)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        expect(!finalSnap.GetNamedBoolean(L"pending", true), "refresh must complete after releasing slow probe");
        const auto finalReadings = finalSnap.GetNamedArray(L"readings");
        expect(finalReadings.Size() == 1 &&
                   std::wstring_view(finalReadings.GetObjectAt(0).GetNamedString(L"id")) == id1,
               "in-flight probe for removed source must not reinsert deleted profile");
        monitor.stop();
    }

    // 3. stop() during active refresh terminates cleanly without leaking handles
    {
        writeTestDpapiCred(root, id2, L"openrouter", L"", L"tok-2");
        const auto beforeSnap = captureResourceSnapshot();
        {
            AiQuotaMonitor monitor;
            monitor.setHttpHookForTest(
                [](void* /*session*/, const std::wstring& /*url*/, const std::wstring& /*method*/,
                   const std::vector<std::pair<std::wstring, std::wstring>>& /*headers*/, const std::string& /*body*/,
                   bool /*ignoreSelfSigned*/, int /*timeoutMs*/) -> std::optional<std::string> {
                    std::this_thread::sleep_for(std::chrono::milliseconds(80));
                    return R"({"data":{"total_credits":5.0,"total_usage":1.0}})";
                });
            Array profiles;
            profiles.Append(makeProfile(id2, L"openrouter", L"", L"StopTest"));
            monitor.triggerRefresh(makeSettings(), profiles, root, true);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            monitor.stop();
        }
        const auto afterSnap = captureResourceSnapshot();
        expect(afterSnap.kernelHandles <= beforeSnap.kernelHandles + 16,
               "AiQuotaMonitor::stop() must clean up worker threads and WinHTTP session handles");
    }
}

static void checkAiQuotaSecurityHardening() {
    // 1. DPAPI encrypt/decrypt round-trip, legacy plaintext compatibility, and corrupted ciphertext degradation
    {
        const std::wstring secret = L"sk-live-batch6a-secret-9876543210";
        auto protectedOpt = AiQuotaMonitor::protectSecret(secret);
        expect(protectedOpt.has_value(), "protectSecret must succeed for valid secret");
        expect(AiQuotaMonitor::isProtectedSecret(*protectedOpt), "protected secret must have dpapi:v1: prefix");
        expect(protectedOpt->find(secret) == std::wstring::npos, "protected secret must not contain raw plaintext");
        expect(protectedOpt->find(L'\r') == std::wstring::npos && protectedOpt->find(L'\n') == std::wstring::npos,
               "protected secret must not contain CRLF");

        bool wasPlain = true;
        auto roundTrip = AiQuotaMonitor::unprotectSecret(*protectedOpt, &wasPlain);
        expect(roundTrip.has_value() && *roundTrip == secret && !wasPlain,
               "unprotectSecret must recover exact plaintext with wasPlain=false");

        auto idempotent = AiQuotaMonitor::protectSecret(*protectedOpt);
        expect(idempotent.has_value() && *idempotent == *protectedOpt,
               "protectSecret on already-protected value must be idempotent");

        auto emptyProt = AiQuotaMonitor::protectSecret(L"");
        auto emptyUnprot = AiQuotaMonitor::unprotectSecret(L"", &wasPlain);
        expect(emptyProt.has_value() && emptyProt->empty() && emptyUnprot.has_value() && emptyUnprot->empty() &&
                   !wasPlain,
               "empty secret must remain empty");

        // Legacy plaintext compatibility
        const std::wstring legacyPlain = L"legacy-plaintext-api-key-v0";
        auto legacyOut = AiQuotaMonitor::unprotectSecret(legacyPlain, &wasPlain);
        expect(legacyOut.has_value() && *legacyOut == legacyPlain && wasPlain,
               "unprotectSecret must smoothly read legacy plaintext with wasPlain=true");

        // Corrupted / invalid ciphertexts must degrade to nullopt without crashing
        for (std::wstring_view badCipher :
             {std::wstring_view{L"dpapi:v1:"}, std::wstring_view{L"dpapi:v1:!!!invalid-base64!!!"},
              std::wstring_view{L"dpapi:v1:AAAA"}, std::wstring_view{L"dpapi:v1:YWJj\r\nZGVm"}}) {
            bool badPlain = true;
            auto res = AiQuotaMonitor::unprotectSecret(badCipher, &badPlain);
            expect(!res.has_value() && !badPlain, "corrupted dpapi ciphertext must degrade safely to nullopt");
        }
    }

    // 2. SSRF URL & HTTP Header CRLF validators
    {
        for (std::wstring_view badUrl : {std::wstring_view{L""},
                                         std::wstring_view{L"file:///C:/Windows/win.ini"},
                                         std::wstring_view{L"ftp://relay.example.com/v1"},
                                         std::wstring_view{L"http://relay.example.com/v1"},
                                         std::wstring_view{L"http://169.254.169.254/latest/meta-data"},
                                         std::wstring_view{L"https://169.254.169.254/latest/meta-data"},
                                         std::wstring_view{L"https://127.0.0.1:8443"},
                                         std::wstring_view{L"https://localhost/v1"},
                                         std::wstring_view{L"https://api.localhost/v1"},
                                         std::wstring_view{L"https://10.0.0.1/v1"},
                                         std::wstring_view{L"https://172.16.0.1/v1"},
                                         std::wstring_view{L"https://192.168.1.1/v1"},
                                         std::wstring_view{L"https://[::1]/v1"},
                                         std::wstring_view{L"https://[::ffff:169.254.169.254]/v1"},
                                         std::wstring_view{L"https://2130706433/v1"},
                                         std::wstring_view{L"https://0x7f000001/v1"},
                                         std::wstring_view{L"https://metadata.google.internal/computeMetadata/v1"},
                                         std::wstring_view{L"https://user:pass@relay.example.com/v1"},
                                         std::wstring_view{L"https://relay.example.com/v1?x=1"},
                                         std::wstring_view{L"https://relay.example.com/v1#frag"},
                                         std::wstring_view{L"https://relay.example.com/v1\r\nX-Injected: 1"},
                                         std::wstring_view{L"https://relay.example.com /v1"},
                                         std::wstring_view{L"https://relay.example.com/../secret"}}) {
            expect(!AiQuotaMonitor::validateRelayUrl(badUrl), "SSRF or malformed relay URL must be rejected");
        }

        for (std::wstring_view goodUrl :
             {std::wstring_view{L"https://relay.example.com"}, std::wstring_view{L"https://relay.example.com:8443/v1"},
              std::wstring_view{L"https://api.sub2api.org/custom/relay"}}) {
            expect(AiQuotaMonitor::validateRelayUrl(goodUrl), "valid public HTTPS relay URL must be accepted");
        }

        expect(AiQuotaMonitor::isSafeHeaderName(L"Authorization"), "valid header name accepted");
        expect(AiQuotaMonitor::isSafeHeaderName(L"X-Codeium-Csrf-Token"), "valid custom header name accepted");
        expect(!AiQuotaMonitor::isSafeHeaderName(L""), "empty header name rejected");
        expect(!AiQuotaMonitor::isSafeHeaderName(L"Bad:Name"), "colon in header name rejected");
        expect(!AiQuotaMonitor::isSafeHeaderName(L"Bad\r\nName"), "CRLF in header name rejected");
        expect(!AiQuotaMonitor::isSafeHeaderName(L"Bad Name"), "space in header name rejected");

        expect(AiQuotaMonitor::isSafeHeaderValue(L"Bearer sk-normal-123"), "normal header value accepted");
        expect(!AiQuotaMonitor::isSafeHeaderValue(L"Bearer sk-evil\r\nX-Injected: 1"), "CRLF in header value rejected");
        expect(!AiQuotaMonitor::isSafeHeaderValue(L"Bearer sk-evil\nX-Injected: 1"), "LF in header value rejected");
        expect(!AiQuotaMonitor::isSafeHeaderValue(L"Bearer sk-evil\rX-Injected: 1"), "CR in header value rejected");
        std::wstring withNul = L"Bearer sk-evil";
        withNul.push_back(L'\0');
        withNul += L"tail";
        expect(!AiQuotaMonitor::isSafeHeaderValue(withNul), "NUL in header value rejected");
    }

    // 3. End-to-end Model persistence: legacy plaintext auto-migration to DPAPI + snapshot redaction + SSRF/CRLF rejection
    auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-aiquota-sec-");
    struct Cleanup {
        Path rootDir;
        bool hadEnv = false;
        std::wstring prevEnv;
        ~Cleanup() {
            std::error_code ec;
            SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", hadEnv ? prevEnv.c_str() : nullptr);
            std::filesystem::remove_all(rootDir, ec);
        }
    } cleanup{root, false, {}};
    if (auto existing = environment(L"DOTISLE_TEST_STORE"); !existing.empty()) {
        cleanup.hadEnv = true;
        cleanup.prevEnv = existing;
    }

    const std::wstring id1 = L"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const std::wstring id2 = L"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    const std::wstring legacyCfgToken = L"legacy-relay-cfg-secret-777";
    const std::wstring legacyProfToken = L"legacy-prof-api-key-888";
    const std::wstring addedCookie = L"sess-cookie-secret-999";

    {
        Object legacySettings;
        Object qCfg;
        qCfg.SetNamedValue(L"enabled", flag(true));
        qCfg.SetNamedValue(L"relayToken", str(legacyCfgToken));
        legacySettings.SetNamedValue(L"AiQuotaMonitor", qCfg);
        Array qSources;
        Object p;
        p.SetNamedValue(L"id", str(id1));
        p.SetNamedValue(L"provider", str(L"newapi"));
        p.SetNamedValue(L"site", str(L"https://relay.example.com"));
        p.SetNamedValue(L"name", str(L"LegacyRelay"));
        p.SetNamedValue(L"apiKey", str(legacyProfToken));
        qSources.Append(p);
        legacySettings.SetNamedValue(L"AiQuotaSources", qSources);
        saveJson(root / L"settings.json", legacySettings);
    }

    SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", L"1");
    Settings server;
    server.name = L"LyricIsland.Settings.test.cpp.aiquotasec";
    server.data = root.wstring();
    server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    auto host =
        CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "ai quota security test host");
    struct HostGuard {
        HWND h;
        ~HostGuard() {
            if (h) DestroyWindow(h);
        }
    } hostGuard{host};

    {
        Model model(server, host);

        // Legacy plaintext settings.json must have been upgraded to DPAPI on load
        const std::wstring migratedRaw(std::wstring_view(readJson(root / L"settings.json")));
        expect(migratedRaw.find(legacyCfgToken) == std::wstring::npos,
               "legacy AiQuotaMonitor plaintext token must be encrypted on disk after load");
        expect(migratedRaw.find(legacyProfToken) == std::wstring::npos,
               "legacy AiQuotaSources plaintext apiKey must be encrypted on disk after load");
        auto migratedObj = Object::Parse(migratedRaw);
        auto migratedCfgTok = std::wstring(
            std::wstring_view(migratedObj.GetNamedObject(L"AiQuotaMonitor").GetNamedString(L"relayToken", L"")));
        auto migratedProfTok = std::wstring(std::wstring_view(
            migratedObj.GetNamedArray(L"AiQuotaSources").GetObjectAt(0).GetNamedString(L"apiKey", L"")));
        expect(AiQuotaMonitor::isProtectedSecret(migratedCfgTok), "migrated config relayToken must use dpapi:v1:");
        expect(AiQuotaMonitor::isProtectedSecret(migratedProfTok), "migrated profile apiKey must use dpapi:v1:");
        expect(AiQuotaMonitor::unprotectSecret(migratedCfgTok) == legacyCfgToken,
               "migrated config relayToken must decrypt back to original");
        expect(AiQuotaMonitor::unprotectSecret(migratedProfTok) == legacyProfToken,
               "migrated profile apiKey must decrypt back to original");

        // aiQuotaSourceAdd with sensitive cookie must persist DPAPI ciphertext and redact snapshot
        Object addPayload, addResp;
        addPayload.SetNamedValue(L"id", str(id2));
        addPayload.SetNamedValue(L"provider", str(L"deepseek"));
        addPayload.SetNamedValue(L"site", str(L""));
        addPayload.SetNamedValue(L"name", str(L"DeepSeekSec"));
        addPayload.SetNamedValue(L"sessionCookie", str(addedCookie));
        model.dispatch(L"aiQuotaSourceAdd", addPayload, addResp);

        const std::wstring afterAddDisk(std::wstring_view(readJson(root / L"settings.json")));
        expect(afterAddDisk.find(addedCookie) == std::wstring::npos,
               "newly added sessionCookie must never be stored in plaintext");
        const std::wstring snapJson(std::wstring_view(addResp.GetNamedObject(L"aiQuota").Stringify()));
        expect(snapJson.find(legacyCfgToken) == std::wstring::npos &&
                   snapJson.find(legacyProfToken) == std::wstring::npos &&
                   snapJson.find(addedCookie) == std::wstring::npos &&
                   snapJson.find(L"dpapi:v1:") == std::wstring::npos,
               "aiQuota snapshot must never expose plaintext or dpapi secrets");

        // aiQuotaSourceAdd must reject SSRF URL and CRLF token
        {
            Object ssrfPayload, ssrfResp;
            ssrfPayload.SetNamedValue(L"id", str(id2));
            ssrfPayload.SetNamedValue(L"provider", str(L"newapi"));
            ssrfPayload.SetNamedValue(L"site", str(L"http://169.254.169.254/latest/meta-data"));
            ssrfPayload.SetNamedValue(L"name", str(L"BadSSRF"));
            bool rejected = false;
            try {
                model.dispatch(L"aiQuotaSourceAdd", ssrfPayload, ssrfResp);
            } catch (const wchar_t*) {
                rejected = true;
            }
            expect(rejected, "aiQuotaSourceAdd must reject SSRF metadata URL");
        }
        {
            Object crlfPayload, crlfResp;
            crlfPayload.SetNamedValue(L"id", str(id2));
            crlfPayload.SetNamedValue(L"provider", str(L"deepseek"));
            crlfPayload.SetNamedValue(L"site", str(L""));
            crlfPayload.SetNamedValue(L"name", str(L"BadCRLF"));
            crlfPayload.SetNamedValue(L"token", str(L"sk-bad\r\nX-Injected: 1"));
            bool rejected = false;
            try {
                model.dispatch(L"aiQuotaSourceAdd", crlfPayload, crlfResp);
            } catch (const wchar_t*) {
                rejected = true;
            }
            expect(rejected, "aiQuotaSourceAdd must reject CRLF token");
        }
        {
            Object badCfg, badCfgResp;
            badCfg.SetNamedValue(L"relayBaseUrl", str(L"http://169.254.169.254"));
            bool rejected = false;
            try {
                model.dispatch(L"aiQuotaConfigure", badCfg, badCfgResp);
            } catch (const wchar_t*) {
                rejected = true;
            }
            expect(rejected, "aiQuotaConfigure must reject SSRF relayBaseUrl");
        }
    }

    // 4. Runtime monitor defense: SSRF URL & CRLF token blocked before HTTP; valid HTTPS + DPAPI inline token allowed
    {
        AiQuotaMonitor monitor;
        std::atomic<int> ssrfOrCrlfCalls{0};
        std::atomic<int> validCalls{0};
        monitor.setHttpHookForTest([&](void* /*session*/, const std::wstring& url, const std::wstring& /*method*/,
                                       const std::vector<std::pair<std::wstring, std::wstring>>& headers,
                                       const std::string& /*body*/, bool /*ignoreSelfSigned*/,
                                       int /*timeoutMs*/) -> std::optional<std::string> {
            if (url.find(L"169.254.169.254") != std::wstring::npos) {
                ssrfOrCrlfCalls.fetch_add(1);
                return std::nullopt;
            }
            for (const auto& [k, v] : headers) {
                if (k.find(L'\r') != std::wstring::npos || k.find(L'\n') != std::wstring::npos ||
                    v.find(L'\r') != std::wstring::npos || v.find(L'\n') != std::wstring::npos) {
                    ssrfOrCrlfCalls.fetch_add(1);
                    return std::nullopt;
                }
            }
            if (url.find(L"relay.example.com") != std::wstring::npos) {
                validCalls.fetch_add(1);
                if (url.find(L"/subscription") != std::wstring::npos) return R"({"hard_limit_usd":30.0})";
                if (url.find(L"/usage") != std::wstring::npos) return R"({"total_usage":500.0})";
            }
            return std::nullopt;
        });

        auto goodEncTok = AiQuotaMonitor::protectSecret(L"sk-good-inline-token");
        auto badCrlfEncTok = AiQuotaMonitor::protectSecret(L"sk-evil\r\nX-Injected: 1");
        expect(goodEncTok.has_value() && badCrlfEncTok.has_value(), "protect test inline tokens");

        Object settings;
        settings.SetNamedValue(L"enabled", flag(true));
        Array profiles;
        {
            Object pSsrf;
            pSsrf.SetNamedValue(L"id", str(L"cccccccccccccccccccccccccccccccc"));
            pSsrf.SetNamedValue(L"provider", str(L"newapi"));
            pSsrf.SetNamedValue(L"site", str(L"http://169.254.169.254"));
            pSsrf.SetNamedValue(L"name", str(L"RuntimeSSRF"));
            pSsrf.SetNamedValue(L"token", str(*goodEncTok));
            profiles.Append(pSsrf);
        }
        {
            Object pCrlf;
            pCrlf.SetNamedValue(L"id", str(L"dddddddddddddddddddddddddddddddd"));
            pCrlf.SetNamedValue(L"provider", str(L"deepseek"));
            pCrlf.SetNamedValue(L"site", str(L""));
            pCrlf.SetNamedValue(L"name", str(L"RuntimeCRLF"));
            pCrlf.SetNamedValue(L"token", str(*badCrlfEncTok));
            profiles.Append(pCrlf);
        }
        {
            Object pGood;
            pGood.SetNamedValue(L"id", str(L"eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee"));
            pGood.SetNamedValue(L"provider", str(L"newapi"));
            pGood.SetNamedValue(L"site", str(L"https://relay.example.com"));
            pGood.SetNamedValue(L"name", str(L"RuntimeGood"));
            pGood.SetNamedValue(L"token", str(*goodEncTok));
            profiles.Append(pGood);
        }

        monitor.triggerRefresh(settings, profiles, root, true);
        Object snap;
        for (int i = 0; i < 100; ++i) {
            snap = monitor.snapshot(settings, profiles, root);
            if (!snap.GetNamedBoolean(L"pending", true)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        expect(!snap.GetNamedBoolean(L"pending", true), "runtime security refresh must finish");
        expect(ssrfOrCrlfCalls.load() == 0, "SSRF URL and CRLF token must be blocked before reaching HTTP transport");
        expect(validCalls.load() == 2, "valid HTTPS relay with DPAPI inline token must complete subscription + usage");
        const std::wstring snapStr(std::wstring_view(snap.Stringify()));
        expect(snapStr.find(L"sk-good-inline-token") == std::wstring::npos &&
                   snapStr.find(L"dpapi:v1:") == std::wstring::npos,
               "monitor snapshot must strip inline tokens");
        monitor.stop();
    }
}

static void checkSurfaceLayout() {
    std::wstring fixed, moving;
    surface_layout::clockDigits(L"18:59", L"19:00", .5f, 0, 10, 20, [&](auto ch, float x, float y, float alpha) {
        if (!y)
            fixed += ch;
        else {
            moving += ch;
            expect(x == 10 || x == 30 || x == 40, "clock digit column");
            expect(std::abs(y) == 10 && alpha == .5f, "clock slide midpoint");
        }
    });
    expect(fixed == L"1:" && moving == L"980509", "only changed digits roll");
    const surface_layout::Axis columns{340, 18, 18, 8};
    const auto last = columns.span(3, 2);
    expect(std::abs(last.start + last.length - 322) < .01f, "grid trailing edge");
    expect(columns.span(3, 0, 2).length + 26 == last.start, "grid span gutter");
    expect(surface_layout::Axis{22, 18, 18, 8}.span(4, 1).length == 0, "narrow grid");
    const RECT work{-1920, 40, 0, 1080};
    const auto first = widget_grid::place(work, {}, {205, 205}, 1.25f, {}, true);
    const RECT occupied[]{first};
    const auto next = widget_grid::place(work, {first.left, first.top}, {425, 205}, 1.25f, occupied, true);
    expect(next.left == first.right + 15 && next.top == first.top, "mixed-size auto placement");
    const auto drop = widget_grid::place(work, {next.left + 5, next.top + 3}, {425, 205}, 1.25f, occupied, false);
    expect(EqualRect(&drop, &next), "drop snaps to the same grid");
    const auto locked = widget_grid::place(work, {-800, 97}, {205, 205}, 1.25f, {}, false, true);
    expect(locked.left == -800 && locked.top == 97, "locked position");
}

static void checkModelFlushPeriodicVsShutdown() {
    auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-flush-test-");
    struct Cleanup {
        Path path;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{root};
    std::filesystem::create_directories(root);
    SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", L"1");
    struct EnvReset {
        ~EnvReset() { SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", nullptr); }
    } envReset;
    auto host =
        CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "flush test host");
    struct HostCleanup {
        HWND hwnd;
        ~HostCleanup() { DestroyWindow(hwnd); }
    } hostCleanup{host};

    auto stagedFile = root / L"staged.txt";
    {
        std::ofstream ofs(stagedFile, std::ios::binary);
        ofs << "batch3-shelf-payload";
    }

    Settings server;
    server.name = L"LyricIsland.Settings.test.cpp.flush";
    server.data = root;
    server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    Model model(server, host);

    Object resp;
    model.dispatch(L"shelfSetMode", Object::Parse(LR"({"persist":false})"), resp);
    Object addPayload;
    addPayload.SetNamedValue(L"path", str(stagedFile.wstring()));
    model.dispatch(L"shelfAdd", addPayload, resp);
    expect(resp.GetNamedObject(L"shelf").GetNamedArray(L"items").Size() == 1, "shelf item staged");

    // Periodic flush (30s checkpoint) must keep in-memory shelf intact when persist == false.
    model.flushPeriodic();
    model.flush(false);
    Object state;
    model.snapshot(state);
    expect(state.GetNamedObject(L"shelf").GetNamedArray(L"items").Size() == 1,
           "periodic flush must not clear non-persistent shelf items");
    expect(!std::filesystem::exists(root / L"shelf.json"),
           "periodic flush must not write shelf.json when persist == false");

    // Write a stale shelf.json and verify shutdown flush clears memory and removes shelf.json.
    {
        std::ofstream ofs(root / L"shelf.json", std::ios::binary);
        ofs << R"({"paths":[]})";
    }
    model.flush(true);
    Object afterShutdown;
    model.snapshot(afterShutdown);
    expect(afterShutdown.GetNamedObject(L"shelf").GetNamedArray(L"items").Size() == 0,
           "shutdown flush must clear non-persistent shelf items");
    expect(!std::filesystem::exists(root / L"shelf.json"),
           "shutdown flush must remove stale shelf.json when persist == false");
}

static void checkInvalidSettingsWriteProtection() {
    auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-invalid-settings-");
    struct Cleanup {
        Path path;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{root};
    std::filesystem::create_directories(root);
    SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", L"1");
    struct EnvReset {
        ~EnvReset() { SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", nullptr); }
    } envReset;
    auto host =
        CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "invalidSettings test host");
    struct HostCleanup {
        HWND hwnd;
        ~HostCleanup() { DestroyWindow(hwnd); }
    } hostCleanup{host};

    const Path settingsPath = root / L"settings.json";
    const std::string corruptedBytes = "{corrupted-json-sentinel: [batch3-must-not-overwrite";
    {
        std::ofstream ofs(settingsPath, std::ios::binary);
        ofs.write(corruptedBytes.data(), static_cast<std::streamsize>(corruptedBytes.size()));
    }

    auto readRawBytes = [&]() {
        std::ifstream ifs(settingsPath, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
    };

    Settings server;
    server.name = L"LyricIsland.Settings.test.cpp.invalid";
    server.data = root;
    server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    Model model(server, host);

    expect(readRawBytes() == corruptedBytes, "Model construction must preserve corrupted settings.json");

    Object resp;
    model.dispatch(L"wechatWarningConfirm", Object{}, resp);
    model.dispatch(L"gesturePractice", Object::Parse(LR"({"id":"batch3-invalid-settings","action":"skip"})"), resp);
    model.dispatch(L"weatherSetCity", Object::Parse(LR"({"city":"Shanghai"})"), resp);
    model.dispatch(L"weatherLocate", Object::Parse(LR"({"city":"Beijing"})"), resp);
    model.dispatch(L"weatherRefresh", Object::Parse(LR"({"city":"Shenzhen"})"), resp);
    model.dispatch(L"clipboardTogglePause", Object{}, resp);

    server.send(L"topEdgeMoveX", L"", 0.42);
    server.send(L"sideDockSnap", L"Right", 0.35);
    server.send(L"sideDockMoveY", L"", 0.65);
    server.send(L"sideDockToTop", L"", 0.55);
    server.send(L"sideDockDetach", L"", 0.0);
    model.input();

    expect(readRawBytes() == corruptedBytes,
           "all settings persistence paths must preserve corrupted settings.json raw bytes");
}

static void checkRendererOffscreenAndRecovery() {
    Renderer renderer;
    Frame emptyFrame;
    expect(!renderer.active(), "fresh renderer starts inactive");
    expect(!renderer.draw(emptyFrame), "draw with null resources must safely return false");
    const float fallbackWidth = renderer.compactWidth(emptyFrame);
    expect(fallbackWidth >= 140.f && fallbackWidth <= 480.f,
           "compactWidth with null resources must return clamped fallback width");

    // Verify PauseRenderer -> ResumeRenderer resets paused flag and allows headless WARP preview.
    renderer.ResumeRenderer(nullptr, 96);
    expect(renderer.active(), "ResumeRenderer activates resources");
    renderer.PauseRenderer();
    renderer.ResumeRenderer(nullptr, 96);
    expect(renderer.active(), "ResumeRenderer after PauseRenderer keeps resources active");
    expect(!renderer.draw(emptyFrame), "draw without backdrop returns false cleanly");
    ProgressPreview prog;
    prog.width = 160;
    prog.animate = false;
    const auto progB64 = renderer.preview(emptyFrame, prog);
    expect(!progB64.empty(), "ResumeRenderer must reset paused and render progress preview via WARP");

    // Verify real D2D/WARP offscreen layoutPreview rendering + non-throwing fs::is_regular_file + WIC pixel readback.
    Renderer offscreenRenderer;
    auto activity = std::make_shared<Activity>();
    activity->card = Card::notice;
    activity->id = L"\\\\?\\Z:\\nonexistent-disconnected-share\\bad\x01name\\app.exe";
    activity->title = L"DotIsle Batch3";
    activity->detail = L"D2D WARP offscreen verification";
    activity->value = L"482910";
    Frame frame;
    frame.activity = activity;
    frame.layoutPreview = true;
    frame.width = 404.f;
    frame.height = 92.f;
    frame.radius = 28.f;
    frame.posY = top;

    const auto pngB64 = offscreenRenderer.preview(frame, std::nullopt);
    expect(!pngB64.empty(), "headless D2D/WARP Renderer::preview must return non-empty Base64 PNG");

    DWORD binarySize = 0;
    expect(CryptStringToBinaryW(pngB64.c_str(), static_cast<DWORD>(pngB64.size()), CRYPT_STRING_BASE64, nullptr,
                                &binarySize, nullptr, nullptr) != FALSE &&
               binarySize > 8,
           "Base64 PNG size query must succeed");
    std::vector<BYTE> pngBytes(binarySize);
    expect(CryptStringToBinaryW(pngB64.c_str(), static_cast<DWORD>(pngB64.size()), CRYPT_STRING_BASE64, pngBytes.data(),
                                &binarySize, nullptr, nullptr) != FALSE,
           "Base64 PNG decode must succeed");
    pngBytes.resize(binarySize);
    expect(pngBytes[0] == 0x89 && pngBytes[1] == 'P' && pngBytes[2] == 'N' && pngBytes[3] == 'G',
           "decoded preview must have valid PNG signature");

    winrt::com_ptr<IWICImagingFactory> wic;
    expect(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      __uuidof(IWICImagingFactory), wic.put_void())),
           "WIC factory creation");
    winrt::com_ptr<IStream> stream;
    expect(SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, stream.put())), "WIC memory stream");
    ULONG written = 0;
    expect(SUCCEEDED(stream->Write(pngBytes.data(), static_cast<ULONG>(pngBytes.size()), &written)) &&
               written == pngBytes.size(),
           "write PNG bytes to stream");
    LARGE_INTEGER zero{};
    expect(SUCCEEDED(stream->Seek(zero, STREAM_SEEK_SET, nullptr)), "rewind PNG stream");

    winrt::com_ptr<IWICBitmapDecoder> decoder;
    expect(SUCCEEDED(wic->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnLoad, decoder.put())),
           "WIC PNG decoder");
    winrt::com_ptr<IWICBitmapFrameDecode> frameDecode;
    expect(SUCCEEDED(decoder->GetFrame(0, frameDecode.put())), "WIC PNG frame 0");
    winrt::com_ptr<IWICFormatConverter> converter;
    expect(SUCCEEDED(wic->CreateFormatConverter(converter.put())), "WIC format converter");
    expect(SUCCEEDED(converter->Initialize(frameDecode.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                           nullptr, 0.0, WICBitmapPaletteTypeCustom)),
           "WIC converter init");
    UINT width = 0, height = 0;
    expect(SUCCEEDED(converter->GetSize(&width, &height)) && width > 0 && height > 0, "decoded PNG dimensions > 0");
    const UINT stride = width * 4;
    std::vector<BYTE> pixels(static_cast<size_t>(stride) * height);
    expect(SUCCEEDED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data())),
           "WIC CopyPixels readback");
    size_t nonZeroPixels = 0;
    for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
        if (pixels[i + 3] > 0 && (pixels[i] > 0 || pixels[i + 1] > 0 || pixels[i + 2] > 0)) {
            ++nonZeroPixels;
        }
    }
    expect(nonZeroPixels > 100, "WIC readback must observe real non-empty rendered D2D/WARP pixels");
}

static void checkDateOnlyTodoSnoozeAndToastOtp() {
    // 1. Date-only todo (empty time) must snooze cleanly without throwing.
    Tasks tasks;
    tasks.today = L"2028-02-28";
    tasks.now = L"14:30";
    Object result;
    auto dateOnly = Object::Parse(LR"({"title":"无时间待办","date":"2028-02-28","time":""})");
    tasks.operate(L"todoSave", dateOnly, result);
    const auto id = field(result, L"id");
    expect(!id.empty(), "date-only todo saved");

    Object snoozeReq;
    snoozeReq.SetNamedValue(L"id", str(id));
    snoozeReq.SetNamedValue(L"minutes", num(10));
    tasks.operate(L"todoSnooze", snoozeReq, result);
    expect(field(tasks.list().GetObjectAt(0), L"snoozeUntil") == L"2028-02-28 14:40",
           "date-only todo snooze from today now + 10m");

    snoozeReq.SetNamedValue(L"minutes", num(60));
    tasks.operate(L"todoSnooze", snoozeReq, result);
    expect(field(tasks.list().GetObjectAt(0), L"snoozeUntil") == L"2028-02-28 15:40",
           "date-only todo subsequent snooze + 60m");

    auto futureDateOnly = Object::Parse(LR"({"title":"未来日期待办","date":"2028-03-05","time":""})");
    tasks.operate(L"todoSave", futureDateOnly, result);
    const auto futureId = field(result, L"id");
    Object futureSnooze;
    futureSnooze.SetNamedValue(L"id", str(futureId));
    futureSnooze.SetNamedValue(L"minutes", num(10));
    tasks.operate(L"todoSnooze", futureSnooze, result);
    expect(field(tasks.list().GetObjectAt(1), L"snoozeUntil") == L"2028-03-05 00:10",
           "future date-only todo snooze from 00:00 + 10m");

    // 2. Multi-line and overlong Toast text sanitization + OTP extraction must never throw or fall back.
    {
        Text detail = L"收到一条新通知";
        Text otp;
        std::vector<Text> elements = {
            L"安全中心\r\n登录提醒",
            L"第一行说明\n您的动态验证码是 905318\t请在5分钟内输入\x07",
        };
        formatToastNotification(elements, true, detail, otp);
        expect(detail != L"收到一条新通知", "multi-line toast must preserve body instead of fallback");
        expect(detail.find(L'\n') == Text::npos && detail.find(L'\r') == Text::npos,
               "multi-line toast must flatten line breaks");
        expect(detail.contains(L"安全中心") && detail.contains(L"905318"), "multi-line toast keeps title and body");
        expect(otp == L"905318", "multi-line toast must extract OTP");
    }
    {
        Text detail = L"收到一条新通知";
        Text otp;
        Text longPrefix(180, L'A');
        std::vector<Text> elements = {
            L"银行通知",
            longPrefix + L"\n您的验证码为 618294，切勿泄露",
        };
        formatToastNotification(elements, true, detail, otp);
        expect(detail != L"收到一条新通知" && !detail.empty() && detail.size() <= 160,
               "overlong toast must truncate safely to <= 160 code points without fallback");
        expect(otp == L"618294", "overlong toast must still extract OTP past display truncation boundary");
    }
    {
        // Surrogate pair (U+1F512 LOCK = D83D DD12) must not be split when truncating.
        const Text withEmoji = {L'A', L'B', static_cast<wchar_t>(0xD83D), static_cast<wchar_t>(0xDD12), L'Z'};
        const auto truncated = sanitizeToastText(withEmoji, 3);
        expect(truncated.size() == 4 && truncated[2] == 0xD83D && truncated[3] == 0xDD12,
               "sanitizeToastText must preserve complete surrogate pair");
    }
}

static void checkGesturePracticeCyclePreservesSelection() {
    auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-practice-cycle-");
    struct Cleanup {
        Path path;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{root};
    std::filesystem::create_directories(root);
    SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", L"1");
    struct EnvReset {
        ~EnvReset() { SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", nullptr); }
    } envReset;
    auto host =
        CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "practice cycle test host");
    struct HostCleanup {
        HWND hwnd;
        ~HostCleanup() { DestroyWindow(hwnd); }
    } hostCleanup{host};

    Settings server;
    server.name = L"LyricIsland.Settings.test.cpp.practice";
    server.data = root;
    server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    Model model(server, host);

    Object resp;
    model.dispatch(L"update", Object::Parse(LR"({"key":"ClickAnywhereExpand","value":true})"), resp);
    model.dispatch(L"update", Object::Parse(LR"({"key":"HoverExpand","value":false})"), resp);
    model.dispatch(L"update", Object::Parse(LR"({"key":"SwipeActivities","value":true})"), resp);
    model.dispatch(L"gesturePractice", Object::Parse(LR"({"id":"practice-cycle","action":"start"})"), resp);

    Object s1;
    model.snapshot(s1);
    expect(s1.GetNamedString(L"activeComponent") == L"practice:first", "practice starts on practice:first");
    expect(s1.GetNamedObject(L"gesturePractice").GetNamedString(L"step") == L"clickExpand",
           "practice starts at clickExpand");

    model.dispatch(L"practiceClickExpand", Object{}, resp);
    model.dispatch(L"practiceClickCollapse", Object{}, resp);
    model.dispatch(L"islandCycle", Object{}, resp);

    Object afterCycle;
    model.snapshot(afterCycle);
    expect(afterCycle.GetNamedString(L"activeComponent") == L"practice:second",
           "islandCycle during practice must keep activeComponent at practice:second");
    expect(afterCycle.GetNamedObject(L"gesturePractice").GetNamedString(L"step") == L"hide",
           "islandCycle during practice must advance step to hide");

    model.dispatch(L"toggleVisibility", Object{}, resp);
    Object afterHide;
    model.snapshot(afterHide);
    expect(!afterHide.GetNamedBoolean(L"islandEnabled"), "first toggleVisibility hides island");
    expect(afterHide.GetNamedObject(L"gesturePractice").GetNamedString(L"step") == L"recover",
           "hide step advances to recover");

    model.dispatch(L"toggleVisibility", Object{}, resp);
    Object afterRecover;
    model.snapshot(afterRecover);
    expect(afterRecover.GetNamedBoolean(L"islandEnabled"), "second toggleVisibility restores island");
    expect(afterRecover.GetNamedObject(L"gesturePractice").GetNamedString(L"step") == L"done",
           "recover step advances to done");

    model.dispatch(L"gesturePractice", Object::Parse(LR"({"id":"practice-cycle","action":"cancel"})"), resp);
    Object afterCancel;
    model.snapshot(afterCancel);
    expect(!afterCancel.HasKey(L"gesturePractice"), "cancel clears gesturePractice from state");
}

static void checkTabularFiguresAndInflatedHitBoxes() {
    // 1. DirectWrite tabular figures (DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES = 1) width stability
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite;
    expect(SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                         reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()))) &&
               dwrite != nullptr,
           "DWriteCreateFactory failed");
    Microsoft::WRL::ComPtr<IDWriteTypography> tabularTypo;
    expect(SUCCEEDED(dwrite->CreateTypography(&tabularTypo)) && tabularTypo != nullptr, "CreateTypography failed");
    DWRITE_FONT_FEATURE feat{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1};
    expect(SUCCEEDED(tabularTypo->AddFontFeature(feat)), "AddFontFeature(TABULAR_FIGURES) failed");

    auto measureWidth = [&](std::wstring_view text, const wchar_t* family, float size, bool applyTabular) -> float {
        Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
        expect(
            SUCCEEDED(dwrite->CreateTextFormat(family, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                               DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &fmt)) &&
                fmt != nullptr,
            "CreateTextFormat failed");
        expect(SUCCEEDED(fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP)), "SetWordWrapping failed");
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        expect(SUCCEEDED(dwrite->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt.Get(), 512.f, 48.f,
                                                  &layout)) &&
                   layout != nullptr,
               "CreateTextLayout failed");
        if (applyTabular && !text.empty()) {
            expect(SUCCEEDED(layout->SetTypography(tabularTypo.Get(),
                                                   DWRITE_TEXT_RANGE{0, static_cast<UINT32>(text.size())})),
                   "SetTypography(tabularTypo) failed");
        }
        DWRITE_TEXT_METRICS tm{};
        expect(SUCCEEDED(layout->GetMetrics(&tm)), "GetMetrics failed");
        return tm.widthIncludingTrailingWhitespace;
    };

    const float w11 = measureWidth(L"11:11", L"Segoe UI", 18.f, true);
    const float w88 = measureWidth(L"88:88", L"Segoe UI", 18.f, true);
    expect(w11 > 0.f && std::abs(w11 - w88) <= 0.05f, "tabularTypo must equalize 11:11 and 88:88 widths");

    // Mixed CJK + English + digit strings (AI Quota / AI Session metadata pattern)
    const float wMixed11 = measureWidth(L"5h 11%   周 11%", L"Segoe UI", 11.5f, true);
    const float wMixed88 = measureWidth(L"5h 88%   周 88%", L"Segoe UI", 11.5f, true);
    expect(wMixed11 > 0.f && std::abs(wMixed11 - wMixed88) <= 0.05f,
           "tabularTypo must equalize mixed CJK/English numeric summary widths");
    const float wSession11 = measureWidth(L"Claude · 11:11 · 11k tok", L"Segoe UI", 10.5f, true);
    const float wSession88 = measureWidth(L"Claude · 88:88 · 88k tok", L"Segoe UI", 10.5f, true);
    expect(wSession11 > 0.f && std::abs(wSession11 - wSession88) <= 0.05f,
           "tabularTypo must equalize AI Session numeric metadata widths");

    // 2. Expanded card 12 controls >= 24x24 DIP hit boxes and round-trip hit tests
    const float w = ActivityLayout::width;
    const float h = ActivityLayout::height;
    const auto markHit = ActivityLayout::inboxMarkAllHitBox(w);
    const auto footHit = ActivityLayout::inboxFooterHitBox(w, h);
    const auto dismissHit = ActivityLayout::inboxRowDismissHitBox(w, 0);
    const auto pauseHit = ActivityLayout::clipboardPauseHitBox(w);
    const auto clearHit = ActivityLayout::clipboardClearHitBox(w);
    const auto pinHit = ActivityLayout::clipboardPinHitBox(w, 0);
    const auto delHit = ActivityLayout::clipboardDeleteHitBox(w, 0);
    const auto aiAppr = ActivityLayout::aiSessionRowGeometry(w, 0, true, true);
    const auto aiNorm = ActivityLayout::aiSessionRowGeometry(w, 0, false, true);
    const auto imRow = ActivityLayout::imRowGeometry(w, 0, true);
    const auto shelfChip = ActivityLayout::shelfChipBox(w, h, 0, 4);
    const auto shelfRemHit = ActivityLayout::shelfChipRemoveHitBox(shelfChip);
    const auto qb = quick_bar::QuickBarLayout::build(false);
    const auto qbCloseHit = qb.closeBtnHitRect();

    expect(markHit.width >= 24.f && markHit.height >= 24.f, "inboxMarkAllHitBox >= 24x24");
    expect(footHit.width >= 24.f && footHit.height >= 24.f, "inboxFooterHitBox >= 24x24");
    expect(dismissHit.width >= 24.f && dismissHit.height >= 24.f, "inboxRowDismissHitBox >= 24x24");
    expect(pauseHit.width >= 24.f && pauseHit.height >= 24.f, "clipboardPauseHitBox >= 24x24");
    expect(clearHit.width >= 24.f && clearHit.height >= 24.f, "clipboardClearHitBox >= 24x24");
    expect(pinHit.width >= 24.f && pinHit.height >= 24.f, "clipboardPinHitBox >= 24x24");
    expect(delHit.width >= 24.f && delHit.height >= 24.f, "clipboardDeleteHitBox >= 24x24");
    expect(aiAppr.approveHitBox.width >= 24.f && aiAppr.approveHitBox.height >= 24.f, "ai approveHitBox >= 24x24");
    expect(aiAppr.rejectHitBox.width >= 24.f && aiAppr.rejectHitBox.height >= 24.f, "ai rejectHitBox >= 24x24");
    expect(aiAppr.focusHitBox.width >= 24.f && aiAppr.focusHitBox.height >= 24.f, "ai focusHitBox >= 24x24");
    expect(aiNorm.dismissHitBox.width >= 24.f && aiNorm.dismissHitBox.height >= 24.f, "ai dismissHitBox >= 24x24");
    expect(imRow.focusHitBox.width >= 24.f && imRow.focusHitBox.height >= 24.f, "im focusHitBox >= 24x24");
    expect(imRow.readHitBox.width >= 24.f && imRow.readHitBox.height >= 24.f, "im readHitBox >= 24x24");
    expect(shelfRemHit.width >= 24.f && shelfRemHit.height >= 24.f, "shelfChipRemoveHitBox >= 24x24");
    expect(qbCloseHit.width() >= 24.f && qbCloseHit.height() >= 24.f, "QuickBar closeBtnHitRect >= 24x24");
    expect(qb.hitTest(qb.closeBtnRect.left - 0.5f, qb.closeBtnRect.top - 0.5f) == quick_bar::HitTarget::CloseButton,
           "QuickBar hitTest accepts inflated close target");
    expect(ActivityLayout::hit(Card::inbox, w, h, markHit.left + 1.f, markHit.top + 0.5f, true) ==
               Control::inboxMarkAllRead,
           "ActivityLayout::hit uses inflated inboxMarkAllHitBox");
    expect(ActivityLayout::hit(Card::clipboard, w, h, clearHit.left + 1.f, clearHit.top + 0.5f, true) ==
               Control::clipboardClear,
           "ActivityLayout::hit uses inflated clipboardClearHitBox");
}

int main() {
    winrt::init_apartment();
    try {
        checkAbi();
        checkTabularFiguresAndInflatedHitBoxes();
        checkDisplayLinks();
        checkSmartDefaultsAndUpgradePreservation();
        checkClipboardLifecycleAndSatellites();
        checkModelFlushPeriodicVsShutdown();
        checkInvalidSettingsWriteProtection();
        checkGesturePracticeCyclePreservesSelection();
        checkRendererOffscreenAndRecovery();
        checkDateOnlyTodoSnoozeAndToastOtp();
        checkSurfaceLayout();
        checkPluginButtons();
        checkAiQuotaSourceRemove();
        checkAiQuotaConcurrentPollingAndLifecycle();
        checkAiQuotaSecurityHardening();
        checkSounds();
        checkSources();
        checkHotkey();
        checkLayout();
        checkDevices();
        checkTelemetryWorker();
        checkDisplays();
        checkTaskbar();
        checkTimers();
        checkTasks();
        checkTracking();
        checkNotifications();
        checkMotion();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    } catch (const winrt::hresult_error& error) {
        std::fprintf(stderr, "%s\n", winrt::to_string(error.message()).c_str());
        return 1;
    } catch (const wchar_t* error) {
        std::fwprintf(stderr, L"%ls\n", error);
        return 1;
    }
    winrt::uninit_apartment();
}
