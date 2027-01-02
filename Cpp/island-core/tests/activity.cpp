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
#include "netease_window.h"
#include "activation.h"
#include "sound.h"
#include "sources.h"
#include "model.h"
#include "widget_grid.h"
#include "session_lifecycle.h"
#include <bit>
#include <cstdio>
#include <fstream>
#include <stdexcept>

using namespace island;

static void expect(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}

static void checkHotkey() {
    expect(Shortcut::parse(L" shift + control + F03").label==L"Ctrl+Shift+F3","hotkey normalization");
    expect(Shortcut::parse(L"meta+alt+R").label==L"Alt+Win+R","hotkey aliases");
    expect(!Shortcut::parse(L"").key,"disable hotkey");
    for (auto invalid : {L"Q",L"Shift+Ctrl",L"Ctrl++A",L"Win+F25",L"Alt+1+2",L"Shift+F0"}) {
        try { Shortcut::parse(invalid); throw std::runtime_error("accepted invalid hotkey"); }
        catch (const wchar_t*) {}
    }
    QuickBinding binding;
    auto key = Shortcut::parse(L"Ctrl+Shift+Alt+F23");
    binding.change(key);
    expect(binding.active(),"hotkey not registered");
    expect(PostThreadMessageW(GetCurrentThreadId(),WM_HOTKEY,80,MAKELPARAM(key.modifiers,key.key)) && binding.pressed(),"hotkey routing");
    binding.change({});
    expect(!binding.active() && !binding.pressed(),"hotkey teardown");
    expect(RegisterHotKey(nullptr,89,key.modifiers,key.key)!=FALSE,"hotkey not released");
    UnregisterHotKey(nullptr,89);

    Settings server;
    server.name = L"LyricIsland.Settings.test.dialog";
    server.inputReady.value = CreateEventW(nullptr,FALSE,FALSE,nullptr);
    server.wake.value = CreateEventW(nullptr,FALSE,FALSE,nullptr);
    auto host = CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    expect(host!=nullptr,"quick reminder host");
    Model model(server,host);
    QuickDialog quick(server);
    auto dialog = quick.open(false);
    expect(dialog && !IsWindowVisible(dialog),"hidden native reminder dialog");
    auto submit = [&] {
        SendMessageW(dialog,WM_COMMAND,IDOK,0);
        model.input();
        quick.receive();
    };
    SetDlgItemTextW(dialog,111,L"20分钟后喝水");
    submit();
    SetDlgItemTextW(dialog,111,L"明天8:00出门");
    submit();
    expect(IsWindow(dialog) && GetWindowTextLengthW(GetDlgItem(dialog,112))>0,"edited preview committed stale draft");
    submit();
    Object state;
    model.snapshot(state);
    expect(!IsWindow(dialog) && state.GetNamedArray(L"todos").Size()==1 &&
        field(state.GetNamedArray(L"todos").GetObjectAt(0),L"title")==L"出门","native reminder confirmation");

    // OSD 总开关仍联动子开关，单独 update 子开关不覆盖兄弟子键
    Object response;
    auto updateHint = [&](View key, bool value) {
        Object payload;
        payload.SetNamedValue(L"key",str(key));
        payload.SetNamedValue(L"value",flag(value));
        model.dispatch(L"update",payload,response);
    };
    auto readHint = [&](View key) {
        Object snap;
        model.snapshot(snap);
        return snap.GetNamedObject(L"settings").GetNamedBoolean(key);
    };
    updateHint(L"MicrophoneMuteHintEnabled",false);
    expect(!readHint(L"MicrophoneMuteHintEnabled") && readHint(L"SystemStateHintsEnabled") &&
        readHint(L"CapsLockHintEnabled") && readHint(L"NumLockHintEnabled") && readHint(L"TouchpadHintEnabled"),
        "microphone sub-toggle update does not overwrite siblings or master");
    updateHint(L"TouchpadHintEnabled",false);
    expect(!readHint(L"TouchpadHintEnabled") && !readHint(L"MicrophoneMuteHintEnabled") &&
        readHint(L"CapsLockHintEnabled") && readHint(L"NumLockHintEnabled") && readHint(L"SystemStateHintsEnabled"),
        "touchpad sub-toggle update keeps sibling states unchanged");
    updateHint(L"CapsLockHintEnabled",false);
    expect(!readHint(L"CapsLockHintEnabled") && readHint(L"NumLockHintEnabled") && readHint(L"SystemStateHintsEnabled"),
        "caps lock sub-toggle update keeps num lock and master on");
    updateHint(L"SystemStateHintsEnabled",false);
    expect(!readHint(L"SystemStateHintsEnabled") && !readHint(L"CapsLockHintEnabled") &&
        !readHint(L"NumLockHintEnabled") && !readHint(L"MicrophoneMuteHintEnabled") && !readHint(L"TouchpadHintEnabled"),
        "OSD master switch off still cascades to all sub-toggles");
    DestroyWindow(host);
}

static void checkSources() {
    MediaPolicy policy;
    policy.ignored = {L"Browser",L"Netease"};
    expect(policy.allows(L"unknown.exe",{}) && !policy.allows(L"explorer.exe",{}),"default player selection");
    expect(!policy.allows(L"CloudMusic.exe",{}) && !policy.allows(L"Chrome.exe",{}),"player exclusions");
    policy.browser = true;
    policy.selectedOnly = true;
    policy.selected = {L"QQMusic",L"Spotify",L"Foobar2000",L"player"};
    expect(!policy.allows(L"unknown.exe",{}) && policy.allows(L"MSedge.exe",{}),"independent browser option");
    expect(policy.allows(L"C:\\Apps\\QQMusic.exe",{}) && policy.allows(L"SpotifyAB.SpotifyMusic!App",{}),"player alias");
    expect(policy.allows(L"foobar2000.exe",{}) && policy.allows(L"Company.Player!App",{}),"player components");
    expect(!policy.allows(L"QQMusic.exe",L"island_media_fixture"),"escaped session pin");
    Text title = L" Artist – Track ", artist;
    normalizeMetadata(L"kwmusic.exe",title,artist);
    expect(title==L"Track" && artist==L"Artist","player metadata split");
    title = L"Artist - Track";
    artist.clear();
    normalizeMetadata(L"other.exe",title,artist);
    expect(artist.empty() && title==L"Artist - Track","unknown player title modified");
}

static void checkSounds() {
    for (auto kind : {L"Soft",L"Glass",L"Bell",L"Connect",L"Bubble",L"Bloom",L"Ripple",L"Breeze",L"Wood",L"Rise",L"Drop",L"Finish"}) {
        auto full = Chime::builtin(kind,100), half = Chime::builtin(kind,50), silent = Chime::builtin(kind,0);
        expect(full.channels==1 && full.rate==44100 && full.samples.size()>=7056 && full.samples.size()<=17640,"cue format");
        expect(full.samples.size()==half.samples.size() && full.samples.size()==silent.samples.size(),"cue length");
        expect(std::ranges::max(full.samples)>1000,"silent source");
        for (size_t index=0; index<full.samples.size(); ++index)
            expect(!silent.samples[index] && half.samples[index]==full.samples[index]/2,"PCM gain");
    }
    std::vector<uint8_t> wave{'R','I','F','F',50,0,0,0,'W','A','V','E','J','U','N','K',1,0,0,0,1,0,
        'f','m','t',' ',16,0,0,0,1,0,2,0,0x40,0x1f,0,0,0,0x7d,0,0,4,0,16,0,'d','a','t','a',4,0,0,0,0,128,255,127};
    expect(Chime::decode(wave,50).samples==std::vector<int16_t>{-16384,16383},"stereo and odd padding");
    for (auto index : {0,4,16,26,30,32,34,38,42,44,50,53}) {
        auto invalid = wave;
        invalid[index] = 255;
        try { Chime::decode(invalid,100); throw std::runtime_error("accepted malformed wave"); }
        catch (const wchar_t*) {}
    }
    Sounds output;
    Object settings;
    Sounds::defaults(settings);
    settings.SetNamedValue(L"TodoSoundEnabled",flag(false));
    settings.SetNamedValue(L"TodoSound",str(L"missing"));
    output.play(settings,L"Todo",true);
    output.play(settings,L"Notification",true);
    expect(!output.active(),"muted or disabled cue opened an output");
}

static void checkDisplays() {
    auto list = displays();
    expect(!list.empty() && list.front().primary,"primary display not found");
    for (const auto& screen : list) {
        expect(resolveDisplay(list,screen.id)==&screen && resolveDisplay(list,screen.device)==&screen,"display identity");
    }
    expect(resolveDisplay(list,L"unplugged")==&list.front(),"missing display fallback");
    auto bounds = placement({-1920,0,0,1040},144,true,0,1,0);
    expect(bounds.left==-1920 && bounds.bottom==1040 && bounds.right==-1920 + std::lround(canvasWidth * 1.5),"negative monitor clamping");
    bounds = placement({0,60,1920,1080},120,false,0.8,0.4,6);
    expect(bounds.left==std::lround(960.0 - canvasWidth * 1.25 / 2.0) && bounds.top==50,"fixed placement should ignore saved drag");
}

static void checkDevices() {
    DeviceQueue queue;
    Devices existing{{L"audio:A",{DeviceKind::headphones,L"Stereo"}}};
    queue.baseline = existing;
    existing.begin()->second.label = L"Hands-free";
    queue.reconcile(existing,true);
    expect(queue.alerts.empty(),"profile change announced");
    existing.emplace(L"pad:B",DeviceEntry{DeviceKind::gamepad,L""});
    queue.reconcile(existing,true);
    queue.reconcile(existing,true);
    expect(queue.alerts.size()==1 && queue.alerts.front().device==DeviceKind::gamepad,"duplicate or missing arrival");
    existing.erase(L"pad:B");
    queue.reconcile(existing,false);
    queue.reconcile({},true);
    expect(queue.alerts.size()==2 && !queue.alerts.back().running && queue.alerts.back().detail==L"Hands-free","removal filter");

    // 1. 快速连续 DBT_DEVICEARRIVAL 抖动防抖合并 + 1600ms 二次延迟复检（首次未就绪，复检就绪）
    {
        using namespace device_hotplug;
        HotplugScheduler sched;
        DeviceQueue q;
        sched.start(1000);
        auto initReq = sched.takeDueScan(1000);
        expect(initReq.has_value() && initReq->reason==ScanReason::initial,"initial scan dispatch");
        expect(!sched.takeDueScan(1010).has_value(),"duplicate in-flight scan blocked");
        expect(sched.onScanCompleted(*initReq,true,1050)==ScanOutcome::applyBaseline,"initial baseline applied");
        q.baseline = Devices{{L"audio:headset",{DeviceKind::headphones,L"Studio"}}};

        // 连续 4 次抖动事件（间隔 100-150ms），应合并为单次防抖扫描
        sched.onDeviceChange(2000);
        sched.onDeviceChange(2100);
        sched.onDeviceChange(2250);
        sched.onDeviceChange(2400);
        expect(!sched.takeDueScan(2999).has_value(),"debounce fired early");
        auto firstHotplug = sched.takeDueScan(3000);
        expect(firstHotplug.has_value() && firstHotplug->reason==ScanReason::hotplugDebounce,"coalesced hotplug debounce scan");

        // 首次扫描完成时移动磁盘卷标/盘符尚未就绪，未产生误报，但自动排期 1600ms 二次复检
        expect(sched.onScanCompleted(*firstHotplug,true,3040)==ScanOutcome::reconcile,"first hotplug reconcile");
        q.reconcile(Devices{{L"audio:headset",{DeviceKind::headphones,L"Studio"}}},true);
        expect(q.alerts.empty(),"no premature alert before volume ready");
        expect(sched.hasPendingRecheck() && sched.recheckDueMs()==3040 + recheckDelayMs,"1600ms secondary recheck scheduled");
        expect(!sched.takeDueScan(4639).has_value(),"recheck fired early");

        // 1600ms 复检时移动磁盘卷标就绪，准确触发一次连接提醒
        auto recheckReq = sched.takeDueScan(4640);
        expect(recheckReq.has_value() && recheckReq->reason==ScanReason::hotplugRecheck,"1600ms recheck dispatched");
        expect(sched.onScanCompleted(*recheckReq,true,4680)==ScanOutcome::reconcile,"recheck reconcile");
        Devices ready{{L"audio:headset",{DeviceKind::headphones,L"Studio"}},{L"E:\\",{DeviceKind::volume,L"WorkDisk (E:\\)"}}};
        q.reconcile(ready,true);
        expect(q.alerts.size()==1 && q.alerts.back().device==DeviceKind::volume && q.alerts.back().running &&
            q.alerts.back().detail==L"WorkDisk (E:\\)","secondary recheck volume arrival");
        expect(!sched.hasPendingRecheck() && !sched.hasScheduledScan() && sched.nextScanDueMs()==0,"event-driven idle after recheck");
        expect(!sched.takeDueScan(4680 + 3000).has_value() && !sched.takeDueScan(4680 + 600000).has_value(),
            "no unconditional 3s steady poll during idle");

        // 2. 复检等待期间收到新热插拔事件：重置并合并调度，避免旧复检风暴
        sched.onDeviceChange(5000);
        auto hp2 = sched.takeDueScan(5600);
        expect(hp2.has_value() && hp2->reason==ScanReason::hotplugDebounce,"second hotplug debounce");
        expect(sched.onScanCompleted(*hp2,true,5620)==ScanOutcome::reconcile,"second hotplug done");
        expect(sched.hasPendingRecheck() && sched.recheckDueMs()==7220,"second recheck scheduled");
        // 在 1600ms 等待期间（6100ms）发生热拔出事件
        sched.onDeviceChange(6100);
        expect(!sched.hasPendingRecheck() && sched.nextScanDueMs()==6700,"new event superseded pending recheck");
        auto unplugReq = sched.takeDueScan(6700);
        expect(unplugReq.has_value() && unplugReq->reason==ScanReason::hotplugDebounce,"unplug debounce dispatched");
        expect(sched.onScanCompleted(*unplugReq,true,6730)==ScanOutcome::reconcile,"unplug reconcile");
        q.reconcile(Devices{{L"audio:headset",{DeviceKind::headphones,L"Studio"}}},true);
        expect(q.alerts.size()==2 && !q.alerts.back().running && q.alerts.back().detail==L"WorkDisk (E:\\)","hot-unplug race alert");

        // 3. 慢后台扫描期间发生新事件：丢弃过期扫描结果并立即合并执行后续扫描
        auto slowReq = sched.takeDueScan(6730 + recheckDelayMs);
        expect(slowReq.has_value() && slowReq->reason==ScanReason::hotplugRecheck,"slow scan dispatched");
        // 后台扫描耗时 900ms，期间（8500ms）又发生新事件
        sched.onDeviceChange(8500);
        expect(!sched.takeDueScan(9100).has_value(),"coalesced while slow scan in-flight");
        expect(sched.onScanCompleted(*slowReq,true,9230)==ScanOutcome::discardStale,"stale slow scan discarded");
        auto followUp = sched.takeDueScan(9230);
        expect(followUp.has_value() && followUp->reason==ScanReason::hotplugDebounce,"coalesced follow-up immediately dispatched");
        expect(sched.onScanCompleted(*followUp,true,9250)==ScanOutcome::reconcile,"follow-up scan accepted");

        // 4. 扫描失败退避 + stop 后旧世代结果丢弃
        auto failReq = sched.takeDueScan(9250 + recheckDelayMs);
        expect(failReq.has_value(),"pre-fail scan dispatched");
        expect(sched.onScanCompleted(*failReq,false,10900)==ScanOutcome::failed,"scan failure reported");
        expect(sched.nextScanDueMs()==10900 + errorBackoffMs,"30s failure backoff");
        sched.stop();
        expect(!sched.isActive() && sched.onScanCompleted(*failReq,true,11000)==ScanOutcome::discardStale,"stopped scheduler ignores stale result");

        // 4b. 首次基线扫描期间收到热插拔 + 连续事件流防抖上界（maxDebounceMs）
        sched.start(20000);
        auto init2 = sched.takeDueScan(20000);
        expect(init2.has_value() && init2->reason==ScanReason::initial,"second initial scan");
        sched.onDeviceChange(20050);
        expect(sched.onScanCompleted(*init2,true,20100)==ScanOutcome::applyBaseline,"initial baseline with concurrent hotplug");
        expect(sched.isBaselineReady() && sched.nextScanDueMs()==20050 + debounceMs,"pending hotplug preserved after initial baseline");
        auto postInitHp = sched.takeDueScan(20050 + debounceMs);
        expect(postInitHp.has_value() && postInitHp->reason==ScanReason::hotplugDebounce,"hotplug after initial baseline dispatched");
        expect(sched.onScanCompleted(*postInitHp,true,20700)==ScanOutcome::reconcile,"hotplug after initial completed");

        // 连续事件流每 400ms 到达一次：必须在 burstStart + maxDebounceMs 触发，不能无限饿死
        for (uint64_t t : {30000ULL, 30400ULL, 30800ULL, 31200ULL, 31600ULL, 32000ULL, 32400ULL}) {
            sched.onDeviceChange(t);
        }
        expect(sched.nextScanDueMs()==30000 + maxDebounceMs,"continuous burst clamped by maxDebounceMs");
        auto bounded = sched.takeDueScan(30000 + maxDebounceMs);
        expect(bounded.has_value() && bounded->reason==ScanReason::hotplugDebounce,"bounded debounce scan dispatched");
        sched.stop();
    }

    // 5. 异步工作线程生命周期、并发 stop/start、异常边界、慢阻塞任务非阻塞停机
    {
        using namespace device_hotplug;
        std::atomic<int> startHooks{0}, exitHooks{0};
        std::atomic<bool> taskEntered{false}, sawCancel{false};
        {
            AsyncScanRunner<Devices> runner;
            runner.start([&] { startHooks.fetch_add(1); }, [&] { exitHooks.fetch_add(1); });
            expect(runner.isRunning(),"async runner started");
            auto ok = runner.submit(ScanRequest{1, 1, ScanReason::initial}, [&](const std::atomic<bool>& cancelled, Devices& out) {
                taskEntered.store(true, std::memory_order_release);
                for (int i = 0; i < 200; ++i) {
                    if (cancelled.load(std::memory_order_acquire)) {
                        sawCancel.store(true, std::memory_order_release);
                        return false;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                out.emplace(L"F:\\", DeviceEntry{DeviceKind::volume, L"F:\\"});
                return true;
            });
            expect(ok,"async submit accepted");
            for (int wait = 0; wait < 200 && !taskEntered.load(std::memory_order_acquire); ++wait) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            expect(taskEntered.load(std::memory_order_acquire),"worker entered scan task");
            runner.stop();
            expect(!runner.isRunning() && !runner.takeCompleted().has_value(),"runner stopped cleanly without leaking stale snapshot");
        }
        expect(startHooks.load()==1 && exitHooks.load()==1 && sawCancel.load(),"worker thread hooks and cooperative cancel");

        // 5b. 并发 stop()/start() 交错：旧 worker 延迟返回不得污染新世代 completed_
        {
            AsyncScanRunner<Devices> runner;
            runner.start();
            std::atomic<bool> entered{false};
            expect(runner.submit(ScanRequest{1, 1, ScanReason::initial}, [&](const std::atomic<bool>& cancelled, Devices& out) {
                entered.store(true, std::memory_order_release);
                while (!cancelled.load(std::memory_order_acquire)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
                out.emplace(L"OLD:\\", DeviceEntry{DeviceKind::volume, L"STALE"});
                return true;
            }), "submit interleave task");
            for (int wait = 0; wait < 200 && !entered.load(std::memory_order_acquire); ++wait) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            std::thread stopper([&] { runner.stop(); });
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            std::thread starter([&] { runner.start(); });
            stopper.join();
            starter.join();
            expect(runner.isRunning() && runner.generation() >= 2, "concurrent stop/start serialized");
            expect(!runner.takeCompleted().has_value(), "old worker must not leak into new generation");
            runner.stop();
        }

        // 5c. 异常边界：任务与钩子抛出异常转为 ok=false 退避，不触发 std::terminate
        {
            AsyncScanRunner<Devices> runner;
            runner.start([] { throw std::runtime_error("start hook boom"); },
                         [] { throw std::runtime_error("exit hook boom"); });
            expect(runner.submit(ScanRequest{1, 1, ScanReason::initial}, [](const std::atomic<bool>&, Devices&) -> bool {
                throw std::runtime_error("scan task boom");
            }), "submit throwing task");
            std::optional<AsyncScanRunner<Devices>::CompletedScan> done;
            for (int wait = 0; wait < 300 && !done; ++wait) {
                done = runner.takeCompleted();
                if (!done) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            expect(done.has_value() && !done->ok && done->snapshot.empty(), "throwing task converted to ok=false");
            runner.stop();
        }

        // 5d. 析构与停机必须取消并同步 join 活跃工作线程（绝不 detach 导致悬空访问或 COM 线程泄漏）
        {
            std::atomic<bool> entered{false};
            std::atomic<bool> sawCancel5d{false};
            std::atomic<bool> exited{false};
            std::atomic<int> exitHooks5d{0};
            {
                AsyncScanRunner<Devices> runner;
                runner.start({}, [&] { exitHooks5d.fetch_add(1, std::memory_order_release); });
                expect(runner.submit(ScanRequest{1, 1, ScanReason::initial}, [&](const std::atomic<bool>& cancelled, Devices&) {
                    entered.store(true, std::memory_order_release);
                    while (!cancelled.load(std::memory_order_acquire)) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    sawCancel5d.store(true, std::memory_order_release);
                    std::this_thread::sleep_for(std::chrono::milliseconds(30));
                    exited.store(true, std::memory_order_release);
                    return false;
                }), "submit active task for destructor join");
                for (int wait = 0; wait < 200 && !entered.load(std::memory_order_acquire); ++wait) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                expect(entered.load(std::memory_order_acquire), "destructor join task entered");
            }
            expect(sawCancel5d.load(std::memory_order_acquire) && exited.load(std::memory_order_acquire) &&
                   exitHooks5d.load(std::memory_order_acquire) == 1,
                   "AsyncScanRunner destructor must cancel and join worker before returning");
        }

        // 5e. 并发 stop() 交错：两个线程同时停止正在执行长任务的 runner，必须都在真实 join 完成后返回
        {
            std::atomic<bool> entered{false};
            std::atomic<bool> finished{false};
            std::atomic<int> exitHooks5e{0};
            AsyncScanRunner<Devices> runner;
            runner.start({}, [&] { exitHooks5e.fetch_add(1, std::memory_order_release); });
            expect(runner.submit(ScanRequest{1, 1, ScanReason::initial}, [&](const std::atomic<bool>& cancelled, Devices&) {
                entered.store(true, std::memory_order_release);
                while (!cancelled.load(std::memory_order_acquire)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(35));
                finished.store(true, std::memory_order_release);
                return false;
            }), "submit task for concurrent stop()");
            for (int wait = 0; wait < 200 && !entered.load(std::memory_order_acquire); ++wait) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            expect(entered.load(std::memory_order_acquire), "concurrent stop task entered");
            std::thread stopA([&] { runner.stop(); });
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            std::thread stopB([&] { runner.stop(); });
            stopA.join();
            stopB.join();
            expect(finished.load(std::memory_order_acquire) && exitHooks5e.load(std::memory_order_acquire) == 1 && !runner.isRunning(),
                   "concurrent stop() callers must both observe complete join");
        }
    }

    auto window = CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    expect(window!=nullptr,"message-only device window");
    auto config = Object::Parse(LR"({"DeviceRemindersEnabled":true,"DeviceDisconnectRemindersEnabled":true,
        "HeadphoneConnectionRemindersEnabled":true,"SpeakerConnectionRemindersEnabled":true,"GamepadConnectionRemindersEnabled":true,
        "MouseConnectionRemindersEnabled":true,"KeyboardConnectionRemindersEnabled":true})");
    DeviceWatch watch;
    for (int pass=0; pass<2; ++pass) {
        watch.poll(window,config,true,GetTickCount64());
        expect(watch.monitoring(),"device listener registered");
        for (int wait=0; wait<600 && !watch.active(); ++wait) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            watch.poll(window,config,true,GetTickCount64());
        }
        expect(watch.active() && watch.baselineReady() && watch.queue.alerts.empty(),"device baseline should complete silently");
        watch.dirty();
        watch.poll(window,config,false,GetTickCount64());
        expect(!watch.monitoring() && !watch.active() && !watch.baselineReady() && watch.queue.baseline.empty() && watch.queue.alerts.empty(),"device teardown");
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
    const auto quota = ActivityLayout::quotaHeaderButtons(ActivityLayout::quotaWidth);
    expect(ActivityLayout::hit(Card::quota,ActivityLayout::quotaWidth,ActivityLayout::quotaHeight,quota[0].left+quota[0].width-5,quota[0].top+10,true)==Control::primary,
        "quota refresh inner edge");
    expect(ActivityLayout::hit(Card::quota,ActivityLayout::quotaWidth,ActivityLayout::quotaHeight,quota[1].left+5,quota[1].top+10,true)==Control::auxiliary,
        "quota settings inner edge");
    expect(ActivityLayout::hit(Card::timer,404,168,48,135,true)==Control::primary, "full-width timer actions");
    auto draft = defaultLayout();
    draft.SetNamedValue(L"enabled",flag(true));
    draft.SetNamedValue(L"elements",Array::Parse(LR"([{"element":6,"x":40,"y":84,"width":300},{"element":36,"x":220,"y":300}])"));
    auto layout = layoutGeometry(draft,14);
    expect(panelHit(layout,44,86)==Control::seek && panelHit(layout,348,86)==Control::surface,"seek geometry");
    expect(panelHit(layout,245,124)==Control::play && panelHit(layout,202,128)!=Control::play,"moved button geometry");
    draft.GetNamedArray(L"modules").GetObjectAt(4).SetNamedValue(L"visible",flag(false));
    for (unsigned alignment : {0u,1u,2u}) {
        draft.SetNamedValue(L"alignment",num(alignment));
        layout = layoutGeometry(draft,20);
        expect(!layout.boxes[6].width && !layout.boxes[7].height,"hidden progress came back");
        expect(layout.boxes[38].width && layout.boxes[39].width,"missing controls");
        for (auto box : layout.boxes) expect(box.left>=0 && box.top>=0 && box.left+box.width<=404 && box.top+box.height<=168,"layout exceeds panel");
    }
}

static void checkTimers() {
    Focus focus;
    Object reply;
    focus.operate(L"timerCreate",Object::Parse(LR"({"mode":"pomodoro","focus":2,"rest":1,"rounds":2})"),reply);
    focus.operate(L"timerCreate",Object::Parse(LR"({"mode":"countdown","duration":3})"),reply);
    focus.operate(L"timerCreate",Object::Parse(LR"({"mode":"stopwatch"})"),reply);
    focus.operate(L"timerCreate",Object::Parse(LR"({"mode":"workflow","stages":[{"seconds":60},{"seconds":120}]})"),reply);
    expect(focus.focused(70000)==62000,"focus measurement crossed a phase boundary");
    expect(!focus.advance(1999),"early completion");
    expect(focus.advance(3600000),"sleep gap did not advance clocks");
    auto items = focus.list();
    auto timer = items.GetObjectAt(0);
    expect(field(timer,L"phase")==L"rest" && field(timer,L"clock")==L"00:01" && timer.GetNamedNumber(L"elapsedMs")==0,"sleep consumed unseen rest");
    expect(items.GetObjectAt(1).GetNamedBoolean(L"finished"),"countdown did not finish");
    expect(field(items.GetObjectAt(2),L"clock")==L"01:00:01","stopwatch drifted");
    auto flow = items.GetObjectAt(3);
    expect(workflowOf(flow).GetNamedBoolean(L"waiting") && !flow.GetNamedBoolean(L"running"),"workflow should wait");
    expect(!focus.advance(999) && focus.advance(1),"rest duration");
    expect(focus.list().GetObjectAt(0).GetNamedNumber(L"round")==2,"wrong focus round");
    expect(focus.advance(2000) && !focus.advance(2000),"final phase fired twice");
    auto action = Object::Parse(LR"({"action":"next","revision":2})");
    action.SetNamedValue(L"id",flow.Lookup(L"id"));
    focus.operate(L"timerAction",action,reply);
    expect(field(focus.list().GetObjectAt(3),L"clock")==L"02:00","next stage missing");
    bool stale = false;
    try { focus.operate(L"timerAction",action,reply); } catch (const wchar_t*) { stale=true; }
    expect(stale,"stale action accepted");
}

static void checkTasks() {
    Tasks tasks;
    tasks.today = L"2028-02-28";
    tasks.now = L"23:55";
    Object result;
    auto item = Object::Parse(LR"({"title":"喝水","date":"2028-02-28","time":"23:55","daily":true})");
    tasks.operate(L"todoSave",item,result);
    auto id = field(result,L"id");
    expect(tasks.poll()==id && tasks.poll().empty(),"daily delivery repeated");
    item.SetNamedValue(L"id",str(id));
    item.SetNamedValue(L"minutes",num(10));
    tasks.operate(L"todoSnooze",item,result);
    tasks.today = L"2028-02-29";
    tasks.now = L"00:05";
    expect(tasks.poll()==id && tasks.poll().empty(),"snooze repeated");
    tasks.now = L"23:55";
    expect(tasks.poll()==id,"snooze consumed next day");
    tasks.operate(L"todoComplete",item,result);
    expect(tasks.list().GetObjectAt(0).GetNamedBoolean(L"completed"),"completion");
    tasks.today = L"2028-03-01";
    expect(!tasks.list().GetObjectAt(0).GetNamedBoolean(L"completed"),"daily reset");
    tasks.quick(L"quickReminderPreview",Object::Parse(LR"({"text":"20分钟后喝水"})"),result);
    expect(field(result,L"date")==L"2028-03-02" && field(result,L"time")==L"00:15","relative reminder");
    Tasks plain;
    plain.today = L"2028-02-28";
    plain.now = L"23:55";
    for (unsigned index=0; index<14; ++index) {
        Object saved;
        plain.operate(L"todoSave",Object::Parse(LR"({"title":"普通待办"})"),saved);
        id = field(saved,L"id");
    }
    Activity card;
    plain.present(card,id);
    expect(card.todoRows.size()==12 && card.todoRows.front().id==id,"新待办必须置于可见首行");
    Object snooze;
    snooze.SetNamedValue(L"id",str(id));
    snooze.SetNamedValue(L"minutes",num(10));
    plain.operate(L"todoSnooze",snooze,result);
    expect(field(plain.list().GetObjectAt(13),L"snoozeUntil")==L"2028-02-29 00:05","无时间待办从当前时刻延后");
    plain.present(card,id);
    expect(card.todoRows.front().clock==L"00:05","延后时间发布到待办摘要");
    Object workbenchDraft;
    plain.quick(L"quickReminderPreview",Object::Parse(LR"({"text":"20分钟后喝水"})"),workbenchDraft,true);
    Object forged;
    forged.SetNamedValue(L"previewToken",workbenchDraft.Lookup(L"previewToken"));
    forged.SetNamedValue(L"clientRequestId",str(L"伪造跨窗口请求"));
    forged.SetNamedValue(L"previewScope",str(L"workbench"));
    try { plain.quick(L"quickReminderCommit",forged,result); throw std::runtime_error("外部字段不能切换速记归属"); }
    catch (const wchar_t*) {}
    plain.drafts.back().expiry = 0;
    plain.quick(L"quickReminderPreview",Object::Parse(LR"({"text":"明天8:00出门"})"),result);
    try { plain.quick(L"quickReminderCommit",forged,result,true); throw std::runtime_error("过期预览不能保存"); }
    catch (const wchar_t*) {}
}

static void checkTracking() {
    Statistics stats;
    Object state;
    stats.load({},L"2028-02-28");
    stats.record(L"2028-02-29",1000,2000,true,4000);
    stats.record(L"2028-02-29",2000,1000,false,0);
    stats.snapshot(state);
    auto screen = state.GetNamedObject(L"screenTime");
    expect(screen.GetNamedNumber(L"todayMs")==1000 && screen.GetNamedNumber(L"yesterdayMs")==1000 && screen.GetNamedNumber(L"todayObservedMs")==2000,"midnight split");
    expect(state.GetNamedObject(L"focusStats").GetNamedArray(L"week").GetNumberAt(6)==4000,"focus day");
    Tasks clock;
    clock.today = L"2028-02-29";
    clock.now = L"09:00";
    Rules rules;
    rules.load({},clock.today);
    auto draft = Object::Parse(LR"({"name":"editor","message":"take a break","executablePath":"C:/Apps/Editor.exe","thresholdMinutes":10})");
    rules.operate(L"appRuleSave",draft,state);
    draft.SetNamedValue(L"trigger",str(L"foregroundDaily"));
    rules.operate(L"appRuleSave",draft,state);
    Text editor = L"c:\\apps\\editor.EXE";
    auto step = [&](Text path,double ms,bool allow=true) { rules.sample(clock,path,ms,true,true,allow); };
    step(editor,0);
    step(L"",0);
    step(editor,0,false);
    step(editor,0);
    expect(rules.alerts.empty(),"startup or paused enter replayed");
    step(L"",0);
    step(editor,0);
    step(L"",0);
    step(editor,0);
    expect(rules.alerts.size()==1,"enter cooldown");
    step(editor,599999);
    expect(rules.alerts.size()==1,"daily fired early");
    step(editor,1);
    step(editor,20000);
    expect(rules.alerts.size()==2,"daily fired twice");
    draft.SetNamedValue(L"id",state.Lookup(L"id"));
    draft.SetNamedValue(L"action",str(L"snoozeForeground10"));
    rules.operate(L"appRuleAction",draft,state);
    step(editor,599999);
    expect(rules.alerts.size()==1,"snooze fired early");
    step(editor,1);
    expect(rules.alerts.size()==2,"snooze lost");
    rules.stop();
    expect(!rules.monitoring && rules.current.empty() && rules.alerts.empty(),"disabled rule still active");
}

static void checkNotifications() {
    expect(Notifications::extractVerificationCode(L"【DotIsle】您的验证码是 482910，5分钟内有效") == L"482910", "chinese otp extraction");
    expect(Notifications::extractVerificationCode(L"Your login code is 7391.") == L"7391", "english otp extraction");
    expect(Notifications::extractVerificationCode(L"今天共走了 12345 步").empty(), "non-otp number ignored");
    SystemMetrics metrics;
    metrics.sample(GetTickCount64() + 5000);
    expect(metrics.memPercent >= 0 && metrics.memPercent <= 100, "system memory percent");
    expect(metrics.memTotalGib > 0 && metrics.memUsedGib >= 0 && metrics.memUsedGib <= metrics.memTotalGib, "system memory capacity");
    auto weather = Weather::parse(L"哈尔滨", Object::Parse(LR"({"current_condition":[{"temp_C":"-7","weatherCode":"326"}],"weather":[{"maxtempC":"0","mintempC":"-15"}]})"));
    expect(weather.GetNamedNumber(L"temperature") == -7 && weather.GetNamedNumber(L"high") == 0 &&
           weather.GetNamedNumber(L"low") == -15 && weather.GetNamedNumber(L"code") == 71, "weather temperature and snow");
    expect(!weather.HasKey(L"forecast") && !weather.HasKey(L"humidity"), "weather omits readings the source did not provide");
    auto detailed = Weather::parse(L"杭州", Object::Parse(LR"({"current_condition":[{"temp_C":"22","weatherCode":"113","FeelsLikeC":"21","humidity":"48"}],"weather":[{"date":"2026-12-03","maxtempC":"26","mintempC":"15","hourly":[{"time":"0","tempC":"16","weatherCode":"113"},{"time":"1200","tempC":"25","weatherCode":"296"}]}]})"));
    auto firstDay = detailed.GetNamedArray(L"forecast").GetObjectAt(0);
    expect(detailed.GetNamedNumber(L"feelsLike") == 21 && detailed.GetNamedNumber(L"humidity") == 48, "weather feels-like and humidity");
    expect(firstDay.GetNamedNumber(L"high") == 26 && firstDay.GetNamedNumber(L"code") == 61 &&
           firstDay.GetNamedArray(L"hours").GetObjectAt(1).GetNamedNumber(L"hour") == 12, "weather daily and hourly forecast");
    for (const auto& bat : queryWirelessBatteries()) {
        expect(bat.percent >= 0 && bat.percent <= 100 && !bat.name.empty(), "wireless battery range");
    }
    QqTransport qq;
    expect(!qq.acceptMessage(R"({"reply":"login","code":1})", 1000), "qq rejected non-zero login");
    expect(qq.acceptMessage(R"({"reply":"login","code":0})", 1000), "qq login accepted");
    expect(qq.acceptMessage(R"({"notify":"song","data":{"title":"Song","singer":"Artist","album":"Album","mid":"abc12345"}})", 1010), "qq song");
    expect(qq.acceptMessage(R"({"notify":"status","data":{"value":3}})", 1020), "qq playing");
    expect(qq.acceptMessage(R"({"notify":"progress","data":{"duration":180000,"playtime":45000}})", 1030), "qq progress");
    expect(qq.acceptMessage(R"({"notify":"lyric","data":{"text":"Hello QQ"}})", 1040), "qq lyric");
    auto q = qq.current();
    expect(q && q->title == L"Song" && q->artist == L"Artist" && q->songId == L"qq:abc12345" && q->playing && q->duration == 180. && q->position == 45. && q->lyric == L"Hello QQ", "qq snapshot");
    expect(qq.acceptMessage(R"({"notify":"status","data":{"value":4}})", 1050), "qq paused");
    auto qp = qq.current();
    expect(qp && !qp->playing && qp->hasProgress && qp->position == 45., "qq pause keeps progress");
    expect(qq.acceptMessage(R"({"notify":"song","data":{"title":"Next","singer":"Artist2","album":"B","id":999}})", 1060), "qq song switch");
    auto qn = qq.current();
    expect(qn && qn->title == L"Next" && !qn->hasProgress && qn->lyric.empty() && qn->songId == L"qqid:999", "qq switch resets progress and lyric");
    expect(OnlineLyrics::urlEncodeUtf8(L"A B+测试") == L"A%20B%2B%E6%B5%8B%E8%AF%95", "online lyrics url encode");
    Lyrics mergedLrc;
    mergedLrc.parse(OnlineLyrics::mergeTranslatedLrc("[00:05.00]Hello world", "[00:05.00]你好世界"));
    auto mergedCue = mergedLrc.at(6.0);
    expect(mergedCue.text == L"Hello world" && mergedCue.translation == L"你好世界", "merged online translation lrc");
    std::string wsPath;
    expect(NeteaseCdp::validWebSocketPath("ws://127.0.0.1:9223/devtools/page/ABC-123", 9223, wsPath) && wsPath == "/devtools/page/ABC-123", "cdp valid ws path");
    expect(!NeteaseCdp::validWebSocketPath("ws://192.168.1.2:9223/devtools/page/ABC", 9223, wsPath), "cdp rejected remote host");
    expect(NeteaseCdp::validSongId(L"2680959706") && !NeteaseCdp::validSongId(L"abc"), "cdp song id validation");
    NeteaseWindow::shutdownAttentionGuard();
    NeteaseWindow::shutdownAttentionGuard();
    expect(!favoriteNeteaseTrack(L"Afterglow", L"Spotify", false).success, "non-netease favorite rejected");
    auto policy = Object::Parse(LR"({"NotificationWhitelistEnabled":true,"NotificationBlacklistEnabled":true,"NotificationAllowedApps":["Example","Blocked"],"NotificationBlockedApps":["blocked"]})");
    expect(Notifications::allows(policy,L"example",L"Test"),"allowed source lost");
    expect(!Notifications::allows(policy,L"app",L"Blocked"),"blocked source shown");
    expect(!Notifications::allows(policy,L"example2",L"Test"),"partial source match");
    auto imPolicy = Object::Parse(LR"({"NotificationWhitelistEnabled":false,"NotificationBlacklistEnabled":false,"WeChatMessageHintsEnabled":false,"FeishuMessageHintsEnabled":true})");
    expect(!Notifications::allows(imPolicy,L"Tencent.WeChat",L"微信"),"wechat toggle ignored");
    expect(Notifications::allows(imPolicy,L"Lark.Feishu",L"飞书"),"feishu toggle blocked");
    Notifications hub;
    Tasks clock;
    clock.today = L"2028-02-29";
    clock.now = L"12:00";
    Activity card;
    for (int index=0; index<205; ++index) {
        card.title = std::to_wstring(index);
        hub.record(L"todo",card,clock);
    }
    auto stored = hub.list();
    expect(stored.Size()==200 && field(stored.GetObjectAt(199),L"title")==L"5" && field(stored.GetObjectAt(0),L"title")==L"204","history order and limit");
    hub.history.items.GetObjectAt(0).SetNamedValue(L"t",num(0));
    hub.prune(1);
    expect(hub.list().Size()==199,"expiry");
    hub.queue.push_back(card);
    hub.stop();
    expect(hub.queue.empty() && !hub.status().GetNamedBoolean(L"listening"),"notification stop");
}

static void checkMotion() {
    Motion options;
    options.curve = {0.,0.,1.,1.};
    Spring width{250};
    expect(width.step(404,0.24,true,options) && std::abs(width.position-327)<1e-4,"linear curve midpoint");
    expect(!width.step(404,0.24,true,options) && width.position==404,"linear curve end");
    options.curve.reset();
    for (int frame=0; frame<180; ++frame) width.step(250,1./120,false,options);
    expect(width.position==250 && !width.velocity,"spring settle");
}

static void checkAbi() {
    struct Buffer { uint8_t* ptr; size_t len; };
    using Call = Buffer(__cdecl*)(const uint8_t*,size_t);
    using Free = void(__cdecl*)(Buffer);
    wchar_t path[32768]{};
    GetModuleFileNameW(nullptr,path,ARRAYSIZE(path));
    auto file = Path(path).parent_path()/L"dotisle_core.dll";
    auto library = LoadLibraryExW(file.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    expect(library!=nullptr,"module load failed");
    auto call = std::bit_cast<Call>(GetProcAddress(library,"dotisle_service_call"));
    auto release = std::bit_cast<Free>(GetProcAddress(library,"dotisle_service_free"));
    expect(call && release,"service exports missing");
    auto invoke = [&](std::string_view line) {
        auto bytes = call(reinterpret_cast<const uint8_t*>(line.data()),line.size());
        std::string json(reinterpret_cast<char*>(bytes.ptr),bytes.len);
        release(bytes);
        return Object::Parse(winrt::to_hstring(json));
    };
    auto meta = invoke(R"({"method":"describe"})").GetNamedObject(L"value");
    expect(field(meta,L"id")==L"core" && meta.GetNamedNumber(L"abi")==1,"wrong module");
    expect(invoke(R"({"method":"health"})").GetNamedObject(L"value").GetNamedBoolean(L"success"),"health");
    expect(!invoke("{").GetNamedBoolean(L"ok"),"malformed service request");
    FreeLibrary(library);
}

static void checkTaskbar() {
    TaskbarProbe centered{nullptr, RECT{0, 1032, 1920, 1080}, RECT{1680, 1032, 1920, 1080}, true};
    auto p1 = computeDockPlacement(centered, L"Auto", 18., 560., 340., 400., 1.0);
    expect(p1.winBottom == 1080 && p1.taskbarHeightDp == 48., "taskbar auto centered baseline");
    expect(p1.winX + p1.cardCenterDp - 200. >= 7.5 && p1.capsuleCenterDp < 240., "taskbar centered docks left without clipping");

    TaskbarProbe leftAlign{nullptr, RECT{0, 1032, 1920, 1080}, RECT{1650, 1032, 1920, 1080}, false};
    auto p2 = computeDockPlacement(leftAlign, L"Auto", 18., 560., 340., 400., 1.0);
    expect(p2.winX + p2.capsuleCenterDp + 170. < 1650., "taskbar left-aligned docks beside tray");
    expect(p2.winX + p2.cardCenterDp + 200. <= 1920., "taskbar card stays inside monitor");

    auto left = computeDockPlacement(centered, L"Free", 0., 560., 340., 400., 1.0);
    auto mid = computeDockPlacement(centered, L"Free", 50., 560., 340., 400., 1.0);
    auto right = computeDockPlacement(centered, L"Free", 100., 560., 340., 400., 1.0);
    expect(left.winX + left.capsuleCenterDp < mid.winX + mid.capsuleCenterDp &&
           mid.winX + mid.capsuleCenterDp < right.winX + right.capsuleCenterDp, "taskbar free mode monotonic");

    RECT monitor{-1920, 0, 0, 1080};
    expect(revealStrip(RECT{-1920, -46, 0, 2}, monitor), "top reveal strip");
    expect(revealStrip(RECT{-1920, 1078, 0, 1126}, monitor), "bottom reveal strip");
    expect(!revealStrip(RECT{-1920, 0, 0, 48}, monitor), "visible top taskbar");
    expect(topDock(RECT{-1920, 0, 0, 48}, monitor), "top dock detected");
    expect(!topDock(RECT{-1920, 1032, 0, 1080}, monitor), "bottom dock detected");
    expect(fullscreenFrame(RECT{-1921, 0, 0, 1080}, monitor, false), "borderless fullscreen");
    expect(!fullscreenFrame(monitor, monitor, true), "maximized captioned window is not fullscreen");

    auto gBottom = computeTaskbarGeometry(p1, false, 640.f);
    expect(gBottom.capsule.width == static_cast<float>(p1.effectiveCapsuleWidthDp) && gBottom.card.top + gBottom.card.height < gBottom.capsule.top, "bottom taskbar clamps capsule width and expands upward");
    auto gTop = computeTaskbarGeometry(p1, true, 640.f);
    expect(gTop.capsule.width == static_cast<float>(p1.effectiveCapsuleWidthDp) && gTop.card.top > gTop.capsule.top + gTop.capsule.height, "top taskbar clamps capsule width and expands downward");

    auto btns = taskbarWidgetButtons(Box{12.f, 200.f, 256.f, 38.f});
    for (size_t i = 0; i < btns.size(); ++i) {
        const auto& b = btns[i].second;
        expect(b.left >= 12.f && b.left + b.width <= 268.f && b.top >= 200.f && b.top + b.height <= 238.f, "taskbar widget button bounds");
        if (i + 1 < btns.size()) expect(b.left + b.width <= btns[i + 1].second.left, "taskbar widget buttons disjoint");
    }
}

static void checkPluginButtons() {
    auto root = std::filesystem::temp_directory_path()/uniqueId(L"dotisle-button-test-");
    struct Cleanup { Path path; ~Cleanup() { std::error_code ec; std::filesystem::remove_all(path,ec); } } cleanup{root};
    auto plugin = root/L"demo";
    saveJson(plugin/L"manifest.json",Object::Parse(LR"({"apiVersion":1,"id":"example.buttons","name":"Buttons","version":"1","views":{"island":[
        {"kind":"button","id":"start","label":"Start","action":{"type":"command","command":"timerCreate","value":{"duration":120}}},
        {"kind":"button","id":"refresh","label":"Refresh","enabledBind":"ready","action":{"type":"event"}}
    ]}})"));
    saveJson(plugin/L"state.json",Object::Parse(LR"({"ready":true})"));
    Extensions extensions;
    extensions.load(root);
    Object args, reply;
    args.SetNamedValue(L"path",str(plugin.wstring()));
    extensions.change(L"pluginInstall",args,reply);
    expect(field(reply,L"pluginId")==L"example.buttons","plugin button install");
    Activity card;
    expect(extensions.present(L"plugin:example.buttons",card) && card.buttons.size()==2,"plugin button display");
    auto box=extensionButtonBox(404,168,0,2);
    auto hit=ActivityLayout::hit(card,404,168,box.left+1,box.top+1);
    expect(hit==Control::extensionFirst && pluginActionKey(card,hit)==L"example.buttons/start","native button hit");
    auto action=extensions.action(L"example.buttons",L"island",L"start");
    expect(field(action,L"command")==L"timerCreate","plugin action lookup");
    extensions.recordAction(L"example.buttons",L"island",L"refresh",nil());
    Object snapshot;
    extensions.snapshot(snapshot);
    expect(snapshot.GetNamedArray(L"pluginActions").Size()==1,"plugin event delivery");
    saveJson(plugin/L"state.json",Object::Parse(LR"({"ready":false})"));
    expect(extensions.refresh(GetTickCount64()),"plugin button conditional refresh");
    Activity disabled;
    extensions.present(L"plugin:example.buttons",disabled);
    box=extensionButtonBox(404,168,1,2);
    expect(ActivityLayout::hit(disabled,404,168,box.left+1,box.top+1)==Control::none,"disabled button never activates");
}

static void checkSurfaceLayout() {
    std::wstring fixed, moving;
    surface_layout::clockDigits(L"18:59",L"19:00",.5f,0,10,20,[&](auto ch,float x,float y,float alpha) {
        if (!y) fixed += ch;
        else {
            moving += ch;
            expect(x==10 || x==30 || x==40,"clock digit column");
            expect(std::abs(y)==10 && alpha==.5f,"clock slide midpoint");
        }
    });
    expect(fixed==L"1:" && moving==L"980509","only changed digits roll");
    const surface_layout::Axis columns{340,18,18,8};
    const auto last = columns.span(3,2);
    expect(std::abs(last.start+last.length-322)<.01f,"grid trailing edge");
    expect(columns.span(3,0,2).length+26 == last.start,"grid span gutter");
    expect(surface_layout::Axis{22,18,18,8}.span(4,1).length == 0,"narrow grid");
    const RECT work{-1920,40,0,1080};
    const auto first = widget_grid::place(work,{}, {205,205},1.25f,{},true);
    const RECT occupied[]{first};
    const auto next = widget_grid::place(work,{first.left,first.top},{425,205},1.25f,occupied,true);
    expect(next.left == first.right+15 && next.top == first.top,"mixed-size auto placement");
    const auto drop = widget_grid::place(work,{next.left+5,next.top+3},{425,205},1.25f,occupied,false);
    expect(EqualRect(&drop,&next),"drop snaps to the same grid");
    const auto locked = widget_grid::place(work,{-800,97},{205,205},1.25f,{},false,true);
    expect(locked.left == -800 && locked.top == 97,"locked position");
}

static void checkSettingsGuardAndMigration() {
    auto dir = std::filesystem::temp_directory_path() / (L"dotisle_statec_test_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    auto settingsPath = dir / L"settings.json";
    const std::string corruptBytes = "{corrupted-settings-state-c\n";
    {
        std::ofstream out(settingsPath, std::ios::binary | std::ios::trunc);
        out.write(corruptBytes.data(), static_cast<std::streamsize>(corruptBytes.size()));
    }

    auto readBytes = [](const Path& p) -> std::string {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };

    wchar_t envBuf[8]{};
    DWORD prevLen = GetEnvironmentVariableW(L"DOTISLE_TEST_STORE", envBuf, 8);
    const bool hadPrevEnv = (prevLen > 0 && prevLen < 8);
    SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", L"1");
    struct EnvRestore {
        Path cleanupDir;
        std::wstring previous;
        bool restorePrevious;
        ~EnvRestore() {
            SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", restorePrevious ? previous.c_str() : nullptr);
            std::error_code e;
            std::filesystem::remove_all(cleanupDir, e);
        }
    } guard{dir, hadPrevEnv ? std::wstring(envBuf, prevLen) : std::wstring(), hadPrevEnv};

    Settings server;
    server.name = L"LyricIsland.Settings.test.cpp.statec";
    server.data = dir.wstring();
    server.inputReady.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    server.wake.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    auto host = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "state c host window");

    {
        Model model(server, host);

        // 1. State C: wechatWarningConfirm and weatherSetCity must reject with preservation error
        Object resp;
        bool rejectedWechat = false;
        try { model.dispatch(L"wechatWarningConfirm", Object{}, resp); }
        catch (const wchar_t*) { rejectedWechat = true; }
        expect(rejectedWechat, "state c wechatWarningConfirm rejected");

        Object cityVal;
        cityVal.SetNamedValue(L"city", str(L"Shanghai"));
        bool rejectedCity = false;
        try { model.dispatch(L"weatherSetCity", cityVal, resp); }
        catch (const wchar_t*) { rejectedCity = true; }
        expect(rejectedCity, "state c weatherSetCity rejected");

        // 2. State C: gesturePractice and weatherRefresh stay in-memory without touching disk
        Object practiceSkip;
        practiceSkip.SetNamedValue(L"id", str(L"test-statec"));
        practiceSkip.SetNamedValue(L"action", str(L"skip"));
        model.dispatch(L"gesturePractice", practiceSkip, resp);
        model.dispatch(L"weatherRefresh", cityVal, resp);

        // 3. State C: all 5 dock/drag input handlers must not overwrite settings.json
        server.send(L"sideDockSnap", L"Right", 0.35);
        server.send(L"taskbarSnap", L"", 25.0);
        server.send(L"sideDockDetach", L"", 0.0);
        server.send(L"sideDockToTop", L"", 0.42);
        server.send(L"topEdgeMoveX", L"", 0.61);
        server.send(L"sideDockMoveY", L"", 0.55);
        model.input();

        expect(readBytes(settingsPath) == corruptBytes, "state c corrupted settings.json preserved byte-for-byte");

        // 4. State B + UTF-8 BOM + malformed Motion.Spring + non-string media entries -> reloadSettings recovers
        const std::string stateB =
            "\xEF\xBB\xBF{"
            "\"sideDock\":{\"edge\":\"Right\"},"
            "\"taskbar\":{\"noLyricDisplay\":{\"customText\":\"LegacyLyric\"}},"
            "\"ReminderPlugins\":{\"hydration\":{\"enabled\":true}},"
            "\"AiSessionMonitor\":{\"enabled\":true},"
            "\"Motion\":{\"Radius\":22,\"Spring\":\"bad-spring\"},"
            "\"SelectedSources\":[\"Netease\",123,null,\"Spotify\"],"
            "\"IgnoredSources\":[true,\"Browser\"],"
            "\"LocalFolders\":[42,\"C:\\\\Lyrics\"]"
            "}";
        {
            std::ofstream out(settingsPath, std::ios::binary | std::ios::trunc);
            out.write(stateB.data(), static_cast<std::streamsize>(stateB.size()));
        }
        Object reloadResp;
        model.dispatch(L"reloadSettings", nil(), reloadResp);
        expect(reloadResp.GetNamedBoolean(L"reloaded", false), "state b reloadSettings succeeds with BOM and malformed subfields");

        Object snap;
        model.snapshot(snap);
        auto cfg = snap.GetNamedObject(L"settings");
        expect(field(cfg.GetNamedObject(L"sideDock"), L"edge") == L"Right", "state b sideDock.edge preserved");
        expect(cfg.GetNamedObject(L"sideDock").GetNamedNumber(L"yRatio") == 0.45, "state b sideDock.yRatio default filled");
        expect(field(cfg.GetNamedObject(L"taskbar").GetNamedObject(L"noLyricDisplay"), L"customText") == L"LegacyLyric", "state b taskbar.noLyricDisplay.customText preserved");
        expect(cfg.GetNamedObject(L"Motion").GetNamedObject(L"Spring").GetNamedNumber(L"Stiffness") == 380.0, "state b Motion.Spring recovered");

        // 5. After recovery, saving resumes normally
        Object practiceResp;
        model.dispatch(L"gesturePractice", practiceSkip, practiceResp);
        expect(readBytes(settingsPath) != stateB, "recovered settings.json persists updates normally");
        Object snapAfter;
        model.snapshot(snapAfter);
        expect(snapAfter.GetNamedObject(L"settings").GetNamedBoolean(L"GesturePracticeSeen", false), "recovered gesturePractice skip updates GesturePracticeSeen");
    }

    DestroyWindow(host);
}

static void checkSessionAndExplorerLifecycle() {
    using namespace session_lifecycle;
    namespace fs = std::filesystem;

    // 1. WM_QUERYENDSESSION / WM_ENDSESSION 立即刷盘与 localapi 端点清理（使用隔离临时目录）
    const auto tempDir = fs::temp_directory_path() / (L"dotisle-session-lifecycle-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    fs::create_directories(tempDir);
    struct TempDirGuard {
        fs::path dir;
        ~TempDirGuard() {
            std::error_code cleanEc;
            fs::remove_all(dir, cleanEc);
        }
    } dirGuard{tempDir};

    const auto endpointPath = tempDir / L"api-endpoint.json";
    {
        std::ofstream ep(endpointPath, std::ios::binary | std::ios::trunc);
        ep << R"({"apiVersion":1,"token":"stale-session-token"})";
    }
    expect(fs::exists(endpointPath), "stale endpoint fixture created");

    Statistics stats;
    stats.load(tempDir, L"2026-12-24");
    stats.record(L"2026-12-24", 12000.0, 12000.0, true, 5000.0);
    expect(!fs::exists(tempDir / L"screen-time.json"), "buffered stats not flushed yet");

    SessionEndCoordinator coord;
    expect(coord.onQueryEndSession(), "WM_QUERYENDSESSION must allow logoff/reboot");
    int flushRuns = 0;
    expect(!coord.onEndSession(false, [&] { ++flushRuns; }), "cancelled WM_ENDSESSION must not flush/exit");
    expect(!coord.hasEnded() && flushRuns == 0 && fs::exists(endpointPath), "cancelled WM_ENDSESSION preserves state");

    expect(coord.onEndSession(true, [&] {
        ++flushRuns;
        stats.flush();
        cleanupLocalApiEndpoint(tempDir);
    }), "WM_ENDSESSION(true) must execute immediate flush and cleanup");
    expect(coord.hasEnded() && flushRuns == 1, "WM_ENDSESSION ran once");
    expect(!coord.onEndSession(true, [&] { ++flushRuns; }), "WM_ENDSESSION must be idempotent");
    expect(flushRuns == 1, "idempotent WM_ENDSESSION did not double-run");
    expect(fs::exists(tempDir / L"screen-time.json") && fs::exists(tempDir / L"focus-stats.json"),
           "buffered screen-time and focus-stats flushed to disk on WM_ENDSESSION");
    expect(!fs::exists(endpointPath), "stale api-endpoint.json removed on WM_ENDSESSION");

    // 2. TaskbarCreated 托盘有界重试 + 侧边停靠栏与副屏灵动岛宿主重同步
    TrayRecoveryState tray;
    int trayAttempts = 0;
    int taskbarResyncs = 0;
    int sideDockResyncs = 0;
    int secondaryResyncs = 0;
    int dirtyMarks = 0;

    bool initialOk = handleExplorerRestart(
        tray, 1000, true,
        [&] { ++trayAttempts; return false; },
        [&] { ++taskbarResyncs; },
        [&] { ++sideDockResyncs; },
        [&] { ++secondaryResyncs; },
        [&] { ++dirtyMarks; });
    expect(!initialOk && trayAttempts == 1, "initial tray add failed as simulated");
    expect(taskbarResyncs == 1 && sideDockResyncs == 1 && secondaryResyncs == 1 && dirtyMarks == 1,
           "TaskbarCreated must resync taskbar, sideDock, and secondaryIslands");
    expect(tray.isPending() && !tray.isExhausted() && tray.nextRetryMs() == 1250, "first retry armed at +250ms");
    expect(!tray.shouldRetry(1249) && tray.shouldRetry(1250), "retry respects backoff window");

    // 第 1 次重试仍失败 -> 退避至 +500ms；第 2 次重试成功 -> 清除待重试状态
    expect(!tray.recordRetryResult(1250, false), "retry #1 failed");
    expect(tray.isPending() && tray.retryCount() == 1 && tray.nextRetryMs() == 1750, "retry #2 scheduled at +500ms");
    expect(tray.recordRetryResult(1750, true), "retry #2 succeeded");
    expect(!tray.isPending() && !tray.isExhausted() && tray.retryCount() == 0, "retry state cleared on success");

    // 持续失败时必须有界停止（最多 kMaxRetryAttempts 次重试）
    tray.onTaskbarCreated(5000, false);
    uint64_t t = 5000;
    for (uint32_t i = 0; i < TrayRecoveryState::kMaxRetryAttempts; ++i) {
        t += TrayRecoveryState::kRetryBackoffMs[i];
        expect(tray.shouldRetry(t), "bounded retry due");
        expect(!tray.recordRetryResult(t, false), "bounded retry failed");
    }
    expect(!tray.isPending() && tray.isExhausted() && !tray.shouldRetry(t + 100000),
           "tray recovery must stop after bounded max attempts");
}

static void checkBackupResetAndClipboardSync() {
    auto root = std::filesystem::temp_directory_path() / (L"dotisle_backup_sync_test_" + std::to_wstring(GetCurrentProcessId()));
    auto srcDir = root / L"src";
    auto dstDir = root / L"dst";
    auto exportWithClipPath = root / L"backup_with_clip.json";
    auto exportNoClipPath = root / L"backup_no_clip.json";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(srcDir / L"clipboard_images", ec);
    std::filesystem::create_directories(dstDir, ec);

    auto readBytes = [](const Path& p) -> std::string {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    auto writeBytes = [](const Path& p, std::string_view data) {
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
    };

    wchar_t envBuf[8]{};
    DWORD prevLen = GetEnvironmentVariableW(L"DOTISLE_TEST_STORE", envBuf, 8);
    const bool hadPrevEnv = (prevLen > 0 && prevLen < 8);
    SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", L"1");
    struct BackupTestGuard {
        Path cleanupDir;
        std::wstring previous;
        bool restorePrevious;
        ~BackupTestGuard() {
            SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", restorePrevious ? previous.c_str() : nullptr);
            std::error_code e;
            std::filesystem::remove_all(cleanupDir, e);
        }
    } guard{root, hadPrevEnv ? std::wstring(envBuf, prevLen) : std::wstring(), hadPrevEnv};

    // Prepare source dataDir with settings (ClipboardMaxItems=5), clipboard_history.json (2 entries), and 1 valid PNG image.
    writeBytes(srcDir / L"settings.json", R"({
        "SettingsTheme": "Dark",
        "CompactWidth": 312,
        "ClipboardHistoryEnabled": true,
        "ClipboardMaxItems": 5,
        "AiQuotaMonitor": {"enabled": true},
        "mailAuthCode": "secret-mail-auth-code-9988"
    })");
    writeBytes(srcDir / L"clipboard_history.json", R"([
        {"id": "cb-r1", "text": "restored-alpha", "pinned": true, "copiedAt": 1700000100},
        {"id": "cb-r2", "text": "restored-beta", "pinned": false, "copiedAt": 1700000050, "imagePath": "clipboard_images/clip1.png"}
    ])");
    const std::string pngBytes = std::string("\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDRsample", 22);
    writeBytes(srcDir / L"clipboard_images" / L"clip1.png", pngBytes);

    auto host = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "backup sync host window");

    // 1. Model::dispatch exportConfigBackup honors includeClipboard/includeClipboardImages and returns counts & metadata
    {
        Settings srcServer;
        srcServer.name = L"LyricIsland.Settings.test.cpp.backupsrc";
        srcServer.data = srcDir.wstring();
        srcServer.inputReady.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        srcServer.wake.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        Model srcModel(srcServer, host);
        Object expReq;
        expReq.SetNamedValue(L"path", str(exportWithClipPath.wstring()));
        expReq.SetNamedValue(L"includeClipboard", flag(true));
        expReq.SetNamedValue(L"includeClipboardImages", flag(true));
        Object expResp;
        expResp.SetNamedValue(L"success", flag(true));
        srcModel.dispatch(L"exportConfigBackup", expReq, expResp);
        expect(expResp.GetNamedBoolean(L"success", false), "exportConfigBackup with clipboard succeeds");
        expect(expResp.GetNamedNumber(L"clipboardEntryCount", -1) == 2.0, "exportConfigBackup returns clipboardEntryCount == 2");
        expect(expResp.GetNamedNumber(L"clipboardImageCount", -1) == 1.0, "exportConfigBackup returns clipboardImageCount == 1");
        expect(expResp.GetNamedNumber(L"skippedImageCount", -1) == 0.0, "exportConfigBackup returns skippedImageCount == 0");
        expect(expResp.GetNamedArray(L"strippedCategories").Size() >= 1, "exportConfigBackup returns strippedCategories");
        expect(expResp.GetNamedArray(L"reenterCredentials").Size() >= 1, "exportConfigBackup returns reenterCredentials");
        const std::string exportedRaw = readBytes(exportWithClipPath);
        expect(exportedRaw.find("restored-alpha") != std::string::npos && exportedRaw.find("clip1.png") != std::string::npos,
               "exported backup archive contains clipboard entries and image");

        // includeClipboard=false with includeClipboardImages=true must NOT include clipboard or report includesClipboardImages=true
        Object expNoClipReq;
        expNoClipReq.SetNamedValue(L"path", str(exportNoClipPath.wstring()));
        expNoClipReq.SetNamedValue(L"includeClipboard", flag(false));
        expNoClipReq.SetNamedValue(L"includeClipboardImages", flag(true));
        Object expNoClipResp;
        expNoClipResp.SetNamedValue(L"success", flag(true));
        srcModel.dispatch(L"exportConfigBackup", expNoClipReq, expNoClipResp);
        expect(expNoClipResp.GetNamedBoolean(L"success", false), "exportConfigBackup without clipboard succeeds");
        expect(expNoClipResp.GetNamedNumber(L"clipboardEntryCount", -1) == 0.0, "exportConfigBackup without clipboard entry count == 0");
        expect(expNoClipResp.GetNamedNumber(L"clipboardImageCount", -1) == 0.0, "exportConfigBackup without clipboard image count == 0");
        const std::string exportedNoClipRaw = readBytes(exportNoClipPath);
        expect(exportedNoClipRaw.find("restored-alpha") == std::string::npos, "no-clip export excludes clipboard entries");
        expect(exportedNoClipRaw.find("\"includesClipboardImages\": false") != std::string::npos,
               "no-clip export sets meta.includesClipboardImages to false");
    }

    // 2. Model::dispatch importConfigBackup & factoryResetConfig hot-reload clipboard_history.json into memory
    writeBytes(dstDir / L"settings.json", R"({
        "SettingsTheme": "Light",
        "CompactWidth": 280,
        "ClipboardHistoryEnabled": true,
        "ClipboardMaxItems": 20
    })");
    {
        Settings dstServer;
        dstServer.name = L"LyricIsland.Settings.test.cpp.backupdst";
        dstServer.data = dstDir.wstring();
        dstServer.inputReady.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        dstServer.wake.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        Model dstModel(dstServer, host);
        // Populate 6 stale in-memory clipboard entries (> imported ClipboardMaxItems=5)
        for (int i = 0; i < 6; ++i) {
            Object capReq;
            capReq.SetNamedValue(L"text", str(L"stale-entry-" + std::to_wstring(i)));
            Object capResp;
            capResp.SetNamedValue(L"success", flag(true));
            dstModel.dispatch(L"clipboardCapture", capReq, capResp);
            expect(capResp.GetNamedBoolean(L"success", false), "seed stale clipboard entry");
        }

        // Import backup (ClipboardMaxItems=5, 2 restored entries): must hot-reload instead of trimming/overwriting with stale cache
        Object impReq;
        impReq.SetNamedValue(L"path", str(exportWithClipPath.wstring()));
        Object impResp;
        impResp.SetNamedValue(L"success", flag(true));
        dstModel.dispatch(L"importConfigBackup", impReq, impResp);
        expect(impResp.GetNamedBoolean(L"success", false), "importConfigBackup succeeds");
        expect(impResp.GetNamedBoolean(L"reloaded", false), "importConfigBackup sets reloaded=true");
        expect(impResp.GetNamedNumber(L"clipboardRestoredCount", -1) == 2.0, "importConfigBackup returns clipboardRestoredCount == 2");
        expect(impResp.GetNamedNumber(L"clipboardImageRestoredCount", -1) == 1.0, "importConfigBackup returns clipboardImageRestoredCount == 1");

        Object snapAfterImport;
        dstModel.snapshot(snapAfterImport);
        auto clipSnap = snapAfterImport.GetNamedObject(L"clipboardHistory");
        expect(clipSnap.GetNamedNumber(L"count", -1) == 2.0, "clipboardHistory hot-reloaded to 2 restored entries");
        auto clipItems = clipSnap.GetNamedArray(L"items");
        bool sawAlpha = false, sawBeta = false;
        for (auto item : clipItems) {
            auto txt = field(item.GetObject(), L"text");
            if (txt == L"restored-alpha") sawAlpha = true;
            if (txt == L"restored-beta") sawBeta = true;
        }
        expect(sawAlpha && sawBeta, "in-memory clipboardHistory matches restored entries");

        // Subsequent clipboard capture must append to restored entries without overwriting them with stale cache
        Object nextCapReq;
        nextCapReq.SetNamedValue(L"text", str(L"post-import-copy"));
        Object nextCapResp;
        nextCapResp.SetNamedValue(L"success", flag(true));
        dstModel.dispatch(L"clipboardCapture", nextCapReq, nextCapResp);
        expect(nextCapResp.GetNamedBoolean(L"success", false), "post-import clipboardCapture succeeds");
        const std::string diskAfterCopy = readBytes(dstDir / L"clipboard_history.json");
        expect(diskAfterCopy.find("restored-alpha") != std::string::npos &&
                   diskAfterCopy.find("restored-beta") != std::string::npos &&
                   diskAfterCopy.find("clipboard_images/clip1.png") != std::string::npos &&
                   diskAfterCopy.find("post-import-copy") != std::string::npos &&
                   diskAfterCopy.find("stale-entry-") == std::string::npos,
               "post-import copy preserves restored clipboard entries and imagePath on disk");

        // Second export after post-import clipboard write must still export the restored clipboard image
        const Path reExportPath = root / L"reexport-with-clipboard.json";
        Object reExpReq;
        reExpReq.SetNamedValue(L"path", str(reExportPath.wstring()));
        reExpReq.SetNamedValue(L"includeClipboard", flag(true));
        reExpReq.SetNamedValue(L"includeClipboardImages", flag(true));
        Object reExpResp;
        reExpResp.SetNamedValue(L"success", flag(true));
        dstModel.dispatch(L"exportConfigBackup", reExpReq, reExpResp);
        expect(reExpResp.GetNamedBoolean(L"success", false), "second exportConfigBackup after import+capture succeeds");
        expect(reExpResp.GetNamedNumber(L"clipboardEntryCount", -1) == 3.0, "second export returns 3 clipboard entries");
        expect(reExpResp.GetNamedNumber(L"clipboardImageCount", -1) == 1.0, "second export preserves clipboardImageCount == 1");

        // 3. factoryResetConfig must also hot-reload clipboard_history.json from disk
        writeBytes(dstDir / L"clipboard_history.json", R"([
            {"id": "cb-reset-1", "text": "disk-state-at-reset", "pinned": false, "copiedAt": 1700000200}
        ])");
        Object resetReq;
        resetReq.SetNamedValue(L"confirmed", flag(true));
        Object resetResp;
        resetResp.SetNamedValue(L"success", flag(true));
        dstModel.dispatch(L"factoryResetConfig", resetReq, resetResp);
        expect(resetResp.GetNamedBoolean(L"success", false) && resetResp.GetNamedBoolean(L"reset", false),
               "factoryResetConfig succeeds");

        Object snapAfterReset;
        dstModel.snapshot(snapAfterReset);
        auto clipAfterReset = snapAfterReset.GetNamedObject(L"clipboardHistory");
        expect(clipAfterReset.GetNamedNumber(L"count", -1) == 1.0, "factoryResetConfig hot-reloads clipboard_history.json");
        expect(clipAfterReset.GetNamedNumber(L"maxItems", -1) == 50.0, "factoryResetConfig resets ClipboardMaxItems to 50");
        auto resetItems = clipAfterReset.GetNamedArray(L"items");
        expect(resetItems.Size() == 1 && field(resetItems.GetAt(0).GetObject(), L"text") == L"disk-state-at-reset",
               "factoryResetConfig clipboardHistory matches disk state");
    }

    DestroyWindow(host);
}

static void checkReturnAfterNotice() {
    auto host = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "创建通知退场测试窗口");
    {
        Settings server;
        server.name = L"LyricIsland.Settings.test.notice_return";
        server.inputReady.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        server.wake.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        server.live.store(std::make_shared<Playback>());
        Model model(server, host);
        Object response;
        auto showNotice = [&] {
            model.dispatch(L"notificationPreview", Object{}, response);
            expect(server.activity.load()->card == Card::notice, "临时通知必须可见");
        };
        auto checkIdle = [&] {
            Object state;
            model.snapshot(state);
            expect(state.GetNamedArray(L"components").Size() == 0 && field(state, L"activeComponent").empty(),
                   "无活动时不能选中音乐");
            expect(server.tier == 0, "通知结束后清除空卡片的展开状态");
        };

        showNotice();
        model.dispatch(L"expand", nil(), response);
        model.dispatch(L"dismissNotice", nil(), response);
        checkIdle();

        Playback track;
        track.ready = true;
        track.key = L"已连接的播放器";
        expect(!track.canPresentMusic(false), "没有曲目的空会话不可展示");
        track.title = L"测试曲目";
        expect(track.canPresentMusic(false) && !track.canPresentMusic(true), "暂停展示遵从用户设置");
        track.playing = true;
        server.live.store(std::make_shared<Playback>(track));
        model.dispatch(L"expand", nil(), response);
        showNotice();
        model.dispatch(L"dismissNotice", nil(), response);
        expect(server.activity.load()->componentCount == 1 && server.activity.load()->card == Card::music && server.tier == 2,
               "播放中恢复原展开卡片");
        showNotice();
        track.playing = false;
        server.live.store(std::make_shared<Playback>(track));
        model.dispatch(L"dismissNotice", nil(), response);
        checkIdle();

        model.dispatch(L"timerCreate", Object::Parse(LR"({"mode":"countdown","duration":90})"), response);
        showNotice();
        model.dispatch(L"dismissNotice", nil(), response);
        expect(server.activity.load()->card == Card::timer && server.tier == 2, "通知离开后回到计时器");
        Object state;
        model.snapshot(state);
        auto timer = state.GetNamedArray(L"timers").GetObjectAt(0);
        auto remove = Object::Parse(LR"({"action":"delete"})");
        remove.SetNamedValue(L"id", timer.Lookup(L"id"));
        remove.SetNamedValue(L"revision", timer.Lookup(L"revision"));
        model.dispatch(L"timerAction", remove, response);
        checkIdle();
    }
    DestroyWindow(host);
}

static void checkWorkbenchModel() {
    const auto root = std::filesystem::temp_directory_path()/uniqueId(L"dotisle-workbench-");
    std::filesystem::create_directories(root);
    const auto previousStore = environment(L"DOTISLE_TEST_STORE");
    SetEnvironmentVariableW(L"DOTISLE_TEST_STORE",L"1");
    struct Cleanup {
        Path root;
        Text previous;
        ~Cleanup() {
            SetEnvironmentVariableW(L"DOTISLE_TEST_STORE",previous.empty() ? nullptr : previous.c_str());
            std::error_code error;
            std::filesystem::remove_all(root,error);
        }
    } cleanup{root,previousStore};
    const auto host = CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    expect(host!=nullptr,"创建工作台模型测试窗口");
    Text todoId,timerId;
    {
        Settings server;
        server.name = L"LyricIsland.Settings.test.cpp.workbench";
        server.data = root;
        server.inputReady.value = CreateEventW(nullptr,FALSE,FALSE,nullptr);
        server.wake.value = CreateEventW(nullptr,FALSE,FALSE,nullptr);
        server.live.store(std::make_shared<Playback>());
        Model model(server,host);
        auto update = [&](View key,bool on) {
            Object value,response;
            value.SetNamedValue(L"key",str(key));
            value.SetNamedValue(L"value",flag(on));
            model.dispatch(L"update",value,response);
        };
        auto send = [&](View command,View text = {},double revision = 0) {
            expect(server.send(Text(command),Text(text),revision),"工作台动作入队");
            model.input();
        };
        auto readState = [&] { Object state; model.snapshot(state); return state; };
        expect(!server.activity.load()->workbench,"非常驻不发布工作台");
        update(L"IslandKeepVisibleEnabled",true);
        update(L"TodoIslandEnabled",true);
        expect(server.activity.load()->workbench && server.activity.load()->workbench->todos.empty(),"空闲仍发布真实空态");
        SYSTEMTIME local{};
        GetLocalTime(&local);
        const auto calendarMonth = std::chrono::year(static_cast<int>(local.wYear))/std::chrono::month(local.wMonth);
        const auto& calendarSnapshot = *server.activity.load()->workbench;
        expect(calendarSnapshot.todosEnabled && calendarSnapshot.dayOfMonth==local.wDay && !calendarSnapshot.dateLabel.empty(),"工作台发布真实日期");
        expect(calendarSnapshot.firstWeekday==static_cast<int>((std::chrono::weekday(std::chrono::sys_days(calendarMonth/std::chrono::day(1))).c_encoding()+6)%7) &&
               calendarSnapshot.daysInMonth==static_cast<int>(static_cast<unsigned>(std::chrono::year_month_day_last(calendarMonth/std::chrono::last).day())),
               "月份网格以周一为首列并保留真实天数");
        expect(calendarSnapshot.daysInPreviousMonth==static_cast<int>(static_cast<unsigned>(std::chrono::year_month_day_last((calendarMonth-std::chrono::months(1))/std::chrono::last).day())),
               "月初周历保留真实上月天数");
        expect(static_cast<unsigned>(std::chrono::year_month_day_last((std::chrono::year(2027)/std::chrono::January-std::chrono::months(1))/std::chrono::last).day())==31u,
               "一月周历跨年上月为31天");
        const auto initialSelected = field(readState(),L"activeComponent");
        const auto initialTier = server.tier.load();
        Object response;
        // 已有普通计时器继续保留，工作台创建不改底层选择和层级。
        model.dispatch(L"timerCreate",Object::Parse(LR"({"mode":"stopwatch","startPaused":true})"),response);
        const auto selected = field(readState(),L"activeComponent");
        const auto tier = server.tier.load();
        const Text longTitle(100,L'长');
        send(L"workbenchAdd",longTitle,1);
        expect(server.workbenchReply.load()->saved && server.workbenchReply.load()->request==1,"普通待办独立回执");
        todoId = server.activity.load()->workbench->todos.front().id;
        send(L"workbenchAdd",longTitle,1);
        expect(readState().GetNamedArray(L"todos").Size()==1,"重复普通待办提交只保存一次");
        send(L"workbenchFocus",todoId);
        timerId = server.activity.load()->workbench->timerId;
        expect(server.activity.load()->workbench->timerValue==L"25:00" && server.activity.load()->workbench->timerRunning,"长待办能启动25分钟专注");
        expect(server.activity.load()->workbench->timerProgress==0.f,"新专注进度来自原计时服务");
        expect(field(readState(),L"activeComponent")==selected && server.tier==tier,"工作台动作保留既有卡片选择");
        send(L"workbenchFocus",todoId);
        expect(readState().GetNamedArray(L"timers").Size()==2,"重复专注复用未结束计时器");
        const auto revision = server.activity.load()->workbench->timerRevision;
        send(L"workbenchTimer",timerId,revision);
        expect(!server.activity.load()->workbench->timerRunning && server.activity.load()->workbench->timerAction==L"resume","工作台暂停");
        send(L"workbenchTimer",timerId,revision);
        expect(!server.activity.load()->workbench->timerRunning && !server.workbenchActionReply.load()->message.empty(),"重复旧版本不反向切换");
        send(L"workbenchTimer",timerId,server.activity.load()->workbench->timerRevision);
        expect(server.activity.load()->workbench->timerRunning,"工作台继续");
        send(L"quickParse",L"明天8:00独立提醒",80);
        const auto quickReply = server.quickReply.load();
        send(L"workbenchParse",L"明天8:00工作台提醒",2);
        auto preview = server.workbenchReply.load();
        expect(!preview->token.empty() && server.quickReply.load()==quickReply,"工作台预览不串独立速记");
        send(L"workbenchTimer",timerId,server.activity.load()->workbench->timerRevision);
        expect(server.workbenchReply.load()==preview,"成功动作不覆盖编辑回执");
        send(L"workbenchTimer",timerId,revision);
        expect(server.workbenchReply.load()==preview,"失败动作也不覆盖编辑回执");
        send(L"workbenchParse",L"明天9:00新预览",3);
        const auto currentPreview = server.workbenchReply.load();
        send(L"workbenchSave",preview->token,4);
        expect(!server.workbenchReply.load()->saved,"旧预览不能提交");
        send(L"workbenchSave",currentPreview->token,5);
        send(L"workbenchSave",currentPreview->token,5);
        expect(server.workbenchReply.load()->saved && readState().GetNamedArray(L"todos").Size()==2,"提醒重复提交只保存一次");
        expect(server.activity.load()->workbench->todos.front().title==L"新预览","提醒提交置于可见首行");
        send(L"workbenchSnooze",todoId);
        const auto snoozed = readState().GetNamedArray(L"todos").GetObjectAt(0);
        send(L"workbenchSnooze",todoId);
        expect(field(readState().GetNamedArray(L"todos").GetObjectAt(0),L"snoozeUntil")==field(snoozed,L"snoozeUntil"),"延后连点只处理一次");
        send(L"workbenchComplete",todoId);
        send(L"workbenchComplete",todoId);
        expect(readState().GetNamedArray(L"todos").GetObjectAt(0).GetNamedBoolean(L"completed"),"无时间待办完成持久化");
        Playback track;
        track.key = L"测试播放器"; track.title = L"测试曲目"; track.playing = true;
        server.live.store(std::make_shared<Playback>(track));
        send(L"refresh");
        expect(server.activity.load()->workbench.has_value(),"音乐期间保持工作台摘要");
        model.dispatch(L"notificationPreview",Object{},response);
        expect(server.activity.load()->card==Card::notice && server.activity.load()->workbench,"通知覆盖保留工作台摘要");
        model.dispatch(L"dismissNotice",nil(),response);
        const auto icsPath = root/L"日程.ics";
        const auto start = std::chrono::system_clock::now()+std::chrono::hours(2);
        {
            std::ofstream ics(icsPath,std::ios::binary);
            ics << "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:VEVENT\r\nUID:workbench-next-meeting\r\nSUMMARY:下一场日程\r\nDTSTART:"
                << std::format("{:%Y%m%dT%H%M%S}Z",std::chrono::floor<std::chrono::seconds>(start))
                << "\r\nDTEND:" << std::format("{:%Y%m%dT%H%M%S}Z",std::chrono::floor<std::chrono::seconds>(start+std::chrono::minutes(30)))
                << "\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";
        }
        model.dispatch(L"calendarConfigure",Object::Parse(LR"({"enabled":true})"),response);
        auto calendarSource = Object::Parse(LR"({"id":"workbench-local","name":"测试日程","kind":"file"})");
        calendarSource.SetNamedValue(L"url",str(icsPath.wstring()));
        model.dispatch(L"calendarSourceAdd",calendarSource,response);
        expect(server.activity.load()->workbench->meetingId==L"workbench-next-meeting" &&
               server.activity.load()->workbench->meetingTitle==L"下一场日程" && !server.activity.load()->workbench->canJoin,
               "工作台从真实本地日程发布下一场及无链接状态");
        send(L"workbenchMeeting",L"workbench-next-meeting");
        expect(!server.workbenchActionReply.load()->message.empty(),"无有效会议链接不能加入");
        model.dispatch(L"calendarSourceRemove",Object::Parse(LR"({"id":"workbench-local"})"),response);
        expect(server.activity.load()->workbench->meetingId.empty(),"移除日程立即清理摘要");
        send(L"workbenchMeeting",L"不存在的UID");
        expect(!server.workbenchActionReply.load()->message.empty(),"加入会议重新验证真实UID");
        send(L"workbenchParse",L"明天8:00禁用草稿",6);
        const auto disabledToken = server.workbenchReply.load()->token;
        update(L"IslandKeepVisibleEnabled",false);
        expect(!server.activity.load()->workbench && !server.workbenchReply.load() && !server.workbenchActionReply.load(),"禁用清理专属快照回执");
        send(L"workbenchAdd",L"禁用不能保存",7);
        send(L"workbenchFocus",todoId);
        send(L"workbenchComplete",server.activity.load()->id);
        expect(readState().GetNamedArray(L"todos").Size()==2 && readState().GetNamedArray(L"timers").Size()==2,"禁用后动作失效");
        update(L"IslandKeepVisibleEnabled",true);
        send(L"workbenchSave",disabledToken,8);
        expect(!server.workbenchReply.load()->saved,"重新启用不复活旧草稿");
        send(L"workbenchAdd",L"迟到提交",1);
        expect(readState().GetNamedArray(L"todos").Size()==2,"迟到请求不能写入");
        update(L"TodoIslandEnabled",false);
        send(L"workbenchAdd",L"关闭待办不能保存",9);
        expect(!server.workbenchReply.load()->saved && server.activity.load()->workbench->todos.empty() &&
               readState().GetNamedArray(L"todos").Size()==2,"模块关闭不发布待办也不接受工作台写操作");
        expect(!server.activity.load()->workbench->todosEnabled,"模块关闭状态发布到工作台");
        update(L"TodoIslandEnabled",true);
        model.flush();
        expect(std::filesystem::exists(root/L"todos.json") && std::filesystem::exists(root/L"timers.json"),"模型动作落到原有存储");
        expect(initialSelected!=selected || initialTier!=tier,"测试确实建立了原有卡片状态");
    }
    {
        Settings server;
        server.name = L"LyricIsland.Settings.test.cpp.workbench.reload";
        server.data = root;
        server.wake.value = CreateEventW(nullptr,FALSE,FALSE,nullptr);
        Model model(server,host);
        Object state; model.snapshot(state);
        const auto todos = state.GetNamedArray(L"todos");
        const auto timers = state.GetNamedArray(L"timers");
        expect(todos.Size()==2 && todos.GetObjectAt(locate(todos,todoId)).GetNamedBoolean(L"completed"),"重启恢复待办完成状态");
        expect(timers.Size()==2 && field(timers.GetObjectAt(locate(timers,timerId)),L"todoId")==todoId,"重启恢复专注关联");
    }
    DestroyWindow(host);
}

static void checkWorkbenchTelemetryRuntime() {
    const auto previousReadAudio=environment(L"DOTISLE_TEST_WORKBENCH_READ_AUDIO");
    SetEnvironmentVariableW(L"DOTISLE_TEST_WORKBENCH_READ_AUDIO",nullptr);
    struct RestoreAudioEnvironment {
        Text previous;
        ~RestoreAudioEnvironment(){SetEnvironmentVariableW(L"DOTISLE_TEST_WORKBENCH_READ_AUDIO",previous.empty()?nullptr:previous.c_str());}
    } restoreAudio{previousReadAudio};
    const auto host = CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    expect(host!=nullptr,"创建工作台采样测试窗口");
    {
        Settings server;
        server.name=L"LyricIsland.Settings.test.workbench.telemetry";
        server.inputReady.value=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        server.wake.value=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        server.live.store(std::make_shared<Playback>());
        Model model(server,host);
        Object settings,response;
        settings.SetNamedValue(L"key",str(L"IslandKeepVisibleEnabled"));
        settings.SetNamedValue(L"value",flag(true));
        model.dispatch(L"update",settings,response);
        auto send=[&](View command,View id={},double revision=0) { expect(server.send(Text(command),Text(id),revision),"工作台采样动作入队");model.input(); };
        expect(!model.perfDiagnostics().GetNamedBoolean(L"workbenchSamplerRunning"),"未打开首页不创建采样线程");
        send(L"workbenchVisible",{},1);
        expect(model.perfDiagnostics().GetNamedBoolean(L"workbenchSamplerRunning"),"可见首页启动独立异步采样");
        const auto requested=model.perfDiagnostics().GetNamedNumber(L"workbenchSamplesRequested");
        send(L"workbenchVisible",{},1);
        expect(model.perfDiagnostics().GetNamedNumber(L"workbenchSamplesRequested")==requested,"重复可见通知不增加采样");
        for(unsigned attempt=0;attempt<50;++attempt){
            const auto diagnostics=model.perfDiagnostics();
            if(diagnostics.GetNamedNumber(L"workbenchSamplesCompleted")>0 && diagnostics.GetNamedNumber(L"telemetryCompletedSamples")>0)break;
            Sleep(10);
        }
        model.tick();
        expect(model.perfDiagnostics().GetNamedNumber(L"workbenchSamplesCompleted")>=1,"异步系统采样完成");
        expect(server.activity.load()->workbench->memPercent>=0 && server.activity.load()->workbench->audioRows.empty(),"内存使用真实指标，测试模式不读取真人音频会话");
        send(L"workbenchAudio",L"master",40);
        expect(!server.workbenchActionReply.load()->message.empty(),"测试模式音频写操作拒绝");
        send(L"workbenchVisible",{},0);
        expect(!model.perfDiagnostics().GetNamedBoolean(L"workbenchSamplerRunning") &&
               server.activity.load()->workbench->cpuHistory.empty() &&
               server.activity.load()->workbench->memHistory.empty() &&
               server.activity.load()->workbench->memPercent==-1,
               "切走首页停采样并释放快照");
        SetEnvironmentVariableW(L"DOTISLE_TEST_WORKBENCH_READ_AUDIO",L"1");
        send(L"workbenchVisible",{},1);
        for(unsigned attempt=0;attempt<50&&model.perfDiagnostics().GetNamedNumber(L"workbenchSamplesCompleted")==0;++attempt)Sleep(10);
        model.tick();
        const auto audioRows=server.activity.load()->workbench->audioRows;
        if(!audioRows.empty()){
            expect(audioRows.front().id==L"master" && audioRows.front().actionId.starts_with(L"master:") && audioRows.front().actionId.size()==23,
                   "只读音频验收主设备使用匿名绑定标识");
            for(size_t row=1;row<audioRows.size();++row)expect(audioRows[row].name==L"音频会话" && audioRows[row].id.size()==24,
                   "测试只读会话不曝光应用标题或路径");
            send(L"workbenchAudio",audioRows.front().actionId,40);
            expect(!server.workbenchActionReply.load()->message.empty(),"只读音频验收仍拒绝实际写入");
        }
        send(L"workbenchVisible",{},0);
        SetEnvironmentVariableW(L"DOTISLE_TEST_WORKBENCH_READ_AUDIO",nullptr);
        send(L"workbenchFocus",{},30);
        send(L"workbenchRest",{},7);
        Object state;model.snapshot(state);
        const auto timers=state.GetNamedArray(L"timers");
        expect(timers.Size()==2 && timers.GetObjectAt(0).GetNamedNumber(L"focus")==1800 &&
               timers.GetObjectAt(1).GetNamedNumber(L"duration")==420 && field(timers.GetObjectAt(1),L"name")==L"休息",
               "专注与休息按用户分钟数创建");
        send(L"workbenchRest",{},7);
        send(L"workbenchFocus",{},121);
        model.snapshot(state);expect(state.GetNamedArray(L"timers").Size()==2,"计时重复去重及分钟范围校验");
        send(L"workbenchVisible",{},1);
        settings.SetNamedValue(L"value",flag(false));model.dispatch(L"update",settings,response);
        expect(!model.perfDiagnostics().GetNamedBoolean(L"workbenchSamplerRunning"),"禁用常驻停止专属采样");
    }
    DestroyWindow(host);
    workbench_audio::Request before,after;
    before.endpointId=L"旧设备";before.edits.push_back({L"master",30});after.nowMs=2;
    auto merged=workbench_audio::coalesce(before,after);
    expect(merged.edits.size()==1 && merged.endpointId==before.endpointId,"普通采样不丢弃待执行音量操作");
    after.endpointId=L"新设备";after.edits.push_back({L"master",60});merged=workbench_audio::coalesce(before,after);
    expect(merged.edits.size()==1 && merged.edits.front().level==60,"设备切换不继承旧设备音量操作");
    expect(workbench_audio::friendlyAppName(L"cloudmusic")==L"网易云音乐" &&
           workbench_audio::friendlyAppName(L"msedge")==L"Edge" &&
           workbench_audio::friendlyAppName(L"spotify")==L"Spotify",
           "音频应用会话友好名称映射");
}

static void checkIpcSnapshotCacheAndAsyncTelemetry() {
    auto host = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(host != nullptr, "ipc snapshot cache test host");
    {
        Settings server;
        server.name = L"LyricIsland.Settings.test.ipc_cache";
        server.inputReady.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        server.wake.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        Model model(server, host);

        Object s1;
        model.snapshot(s1);
        auto d1 = model.perfDiagnostics();
        const double todosAfter1 = d1.GetNamedNumber(L"todosRebuilds", -1);
        const double rulesAfter1 = d1.GetNamedNumber(L"rulesRebuilds", -1);
        const double timersAfter1 = d1.GetNamedNumber(L"timersRebuilds", -1);
        const double notifsAfter1 = d1.GetNamedNumber(L"notificationsRebuilds", -1);
        expect(todosAfter1 == 1.0 && rulesAfter1 == 1.0 && timersAfter1 == 1.0 && notifsAfter1 == 1.0,
               "first snapshot builds each collection list once");

        // 连续多次未变更快照：各集合缓存全部命中，不重复 Stringify+Parse
        for (int i = 0; i < 8; ++i) {
            Object sx;
            model.snapshot(sx);
        }
        auto d2 = model.perfDiagnostics();
        expect(d2.GetNamedNumber(L"todosRebuilds", -1) == 1.0, "repeated unchanged snapshots hit todos list cache");
        expect(d2.GetNamedNumber(L"rulesRebuilds", -1) == 1.0, "repeated unchanged snapshots hit rules list cache");
        expect(d2.GetNamedNumber(L"timersRebuilds", -1) == 1.0, "repeated unchanged snapshots hit timers list cache");
        expect(d2.GetNamedNumber(L"notificationsRebuilds", -1) == 1.0, "repeated unchanged snapshots hit notifications list cache");

        // 变更待办：仅 todos 重建次数递增并立即在快照中可见，rules/timers/notifications 保持缓存命中
        Object addTodo;
        addTodo.SetNamedValue(L"title", str(L"缓存失效验证待办"));
        addTodo.SetNamedValue(L"date", str(L"2026-12-25"));
        addTodo.SetNamedValue(L"time", str(L"09:30"));
        addTodo.SetNamedValue(L"repeat", str(L"none"));
        Object addResp;
        addResp.SetNamedValue(L"success", flag(true));
        model.dispatch(L"todoSave", addTodo, addResp);

        Object s3;
        model.snapshot(s3);
        auto todos = s3.GetNamedArray(L"todos");
        expect(todos.Size() == 1 && field(todos.GetObjectAt(0), L"title") == L"缓存失效验证待办",
               "todoSave immediately reflected in next snapshot");
        auto d3 = model.perfDiagnostics();
        expect(d3.GetNamedNumber(L"todosRebuilds", -1) >= 2.0, "todos cache invalidated after todoSave");
        expect(d3.GetNamedNumber(L"rulesRebuilds", -1) == 1.0, "rules cache untouched by todoSave");
        expect(d3.GetNamedNumber(L"timersRebuilds", -1) == 1.0, "timers cache untouched by todoSave");
        expect(d3.GetNamedNumber(L"notificationsRebuilds", -1) == 1.0, "notifications cache untouched by todoSave");
        expect(d3.GetNamedNumber(L"telemetryAsyncDispatches", 0) >= 1.0, "metrics dispatched asynchronously");
    }
    DestroyWindow(host);
}

int main() {
    winrt::init_apartment();
    try {
        checkAbi();
        checkSurfaceLayout();
        checkPluginButtons();
        checkSounds();
        checkSources();
        checkHotkey();
        checkLayout();
        checkDevices();
        checkDisplays();
        checkTaskbar();
        checkTimers();
        checkTasks();
        checkTracking();
        checkNotifications();
        checkMotion();
        checkSettingsGuardAndMigration();
        checkSessionAndExplorerLifecycle();
        checkBackupResetAndClipboardSync();
        checkReturnAfterNotice();
        checkWorkbenchModel();
        checkWorkbenchTelemetryRuntime();
        checkIpcSnapshotCacheAndAsyncTelemetry();
    } catch (const std::exception& error) { std::fprintf(stderr,"%s\n",error.what()); return 1; }
      catch (const winrt::hresult_error& error) { std::fprintf(stderr,"winrt 0x%08lX: %s\n",static_cast<unsigned long>(error.code().value),winrt::to_string(error.message()).c_str()); return 1; }
      catch (const wchar_t* error) { std::fwprintf(stderr,L"%ls\n",error); return 1; }
      catch (HRESULT hr) { std::fprintf(stderr,"HRESULT 0x%08lX\n",static_cast<unsigned long>(hr)); return 1; }
      catch (...) { std::fprintf(stderr,"unknown exception\n"); return 1; }
    winrt::uninit_apartment();
}
