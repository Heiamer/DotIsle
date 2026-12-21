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
#include "widget_target_security.h"
#include <bit>
#include <cstdio>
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
    bounds = placement({0,60,1280,1024},120,false,0.8,0.4,6);
    expect(bounds.left==std::lround(640.0 - canvasWidth * 1.25 / 2.0) && bounds.top==50,"fixed placement should ignore saved drag");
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
    auto window = CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    expect(window!=nullptr,"message-only device window");
    auto config = Object::Parse(LR"({"DeviceRemindersEnabled":true,"DeviceDisconnectRemindersEnabled":true,
        "HeadphoneConnectionRemindersEnabled":true,"SpeakerConnectionRemindersEnabled":true,"GamepadConnectionRemindersEnabled":true,
        "MouseConnectionRemindersEnabled":true,"KeyboardConnectionRemindersEnabled":true})");
    DeviceWatch watch;
    for (int pass=0; pass<2; ++pass) {
        watch.poll(window,config,true,GetTickCount64());
        expect(watch.active() && watch.queue.alerts.empty(),"device baseline should be silent");
        watch.dirty();
        watch.poll(window,config,false,GetTickCount64());
        expect(!watch.active() && watch.queue.baseline.empty() && watch.queue.alerts.empty(),"device teardown");
    }
    DestroyWindow(window);
}

static void checkLayout() {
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
    expect(gBottom.capsule.width == 640.f && gBottom.card.top + gBottom.card.height < gBottom.capsule.top, "bottom taskbar expands upward at 640dp");
    auto gTop = computeTaskbarGeometry(p1, true, 640.f);
    expect(gTop.capsule.width == 640.f && gTop.card.top > gTop.capsule.top + gTop.capsule.height, "top taskbar expands downward at 640dp");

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

static void checkWidgetTargetSecurity() {
    // Valid display links (strictly https:// and mailto: only, including valid IPv6 and ports)
    expect(isSafeDisplayLink(L"https://dotisle.app"), "https display link accepted");
    expect(isSafeDisplayLink(L"HTTPS://DotIsle.App:443/docs?tab=1#top"), "uppercase https display link accepted");
    expect(isSafeDisplayLink(L"https://[::1]/"), "ipv6 https display link accepted");
    expect(isSafeDisplayLink(L"https://[::1]:8443/docs"), "ipv6 with port https display link accepted");
    expect(isSafeDisplayLink(L"https://dotisle.app:65535/"), "max valid port accepted");
    expect(isSafeDisplayLink(L"mailto:support@dotisle.app"), "mailto display link accepted");
    expect(isSafeDisplayLink(L"MAILTO:team@dotisle.app?subject=Hello"), "uppercase mailto display link accepted");

    // Blocked display links (including malformed IPv6 bracket tails and invalid ports)
    const std::wstring nulUrl(L"https://dotisle.app\0evil", 24);
    for (std::wstring_view badLink : {
             std::wstring_view{L""},
             std::wstring_view{L"http://dotisle.app"},
             std::wstring_view{L"https://"},
             std::wstring_view{L"https:///path"},
             std::wstring_view{L"https://:443/path"},
             std::wstring_view{L"https://[::1]garbage/"},
             std::wstring_view{L"https://[::1]:99999/"},
             std::wstring_view{L"https://[::1]:65536/"},
             std::wstring_view{L"https://[::1]:0/"},
             std::wstring_view{L"https://[::1]:/"},
             std::wstring_view{L"https://[::1]:abc/"},
             std::wstring_view{L"https://[::1]:80:80/"},
             std::wstring_view{L"https://[]/"},
             std::wstring_view{L"https://dotisle.app:99999/"},
             std::wstring_view{L"https://dotisle.app:0/"},
             std::wstring_view{L"https://dotisle.app:abc/"},
             std::wstring_view{L" https://dotisle.app"},
             std::wstring_view{L"https://dotisle.app "},
             std::wstring_view{L"https://dotisle.app\r\n"},
             std::wstring_view{L"file:///C:/Windows/System32/calc.exe"},
             std::wstring_view{L"mailto:"},
             std::wstring_view{L"mailto:@dotisle.app"},
             std::wstring_view{L"C:\\Windows\\System32\\notepad.exe"},
             std::wstring_view{L"C:\\Users\\Public\\marker.bat"},
             std::wstring_view{L"C:\\Users\\Public\\marker.hta"},
             std::wstring_view{L"\\\\127.0.0.1\\share\\x"},
             std::wstring_view{L"//server/share/a"},
             std::wstring_view{L"\\\\?\\UNC\\127.0.0.1\\share\\a"},
             std::wstring_view{nulUrl},
         }) {
        expect(!isSafeDisplayLink(badLink), "unsafe display link rejected");
    }

    // Valid widget targets (launcher / appFolder allow https://, mailto:, safe local paths, .exe, and .lnk)
    for (std::wstring_view okTarget : {
             std::wstring_view{L"https://dotisle.app/guide"},
             std::wstring_view{L"https://[::1]:8443/"},
             std::wstring_view{L"mailto:support@dotisle.app"},
             std::wstring_view{L"C:\\"},
             std::wstring_view{L"C:\\Users\\Public\\Documents"},
             std::wstring_view{L"D:/Notes/readme.md"},
             std::wstring_view{L"C:\\Users\\Public\\photo.png"},
             std::wstring_view{L"C:\\Windows\\explorer.exe"},
             std::wstring_view{L"C:/Windows/System32/calc.exe"},
             std::wstring_view{L"C:\\Tools\\应用.lnk"},
         }) {
        expect(isSafeWidgetTarget(okTarget), "safe widget target accepted");
    }

    // Strict local path (photo/folder/icon) must still reject .exe and .lnk
    expect(isSafeLocalPath(L"C:\\Images\\图标.png"), "safe local icon path accepted");
    expect(isSafeLocalPath(L"C:\\Users\\Public\\Photos"), "safe local folder accepted");
    expect(!isSafeLocalPath(L"C:\\Windows\\explorer.exe"), "local folder/icon rejects .exe");
    expect(!isSafeLocalPath(L"C:\\Tools\\应用.lnk"), "local folder/icon rejects .lnk");

    // Blocked widget targets (UNC, device/extended, relative, traversal, ADS, trailing dot/space, dangerous scripts)
    const std::wstring nulPath(L"C:\\Users\\Public\\a.txt\0.exe", 26);
    for (std::wstring_view badTarget : {
             std::wstring_view{L""},
             std::wstring_view{L"http://dotisle.app"},
             std::wstring_view{L"https://[::1]garbage/"},
             std::wstring_view{L"https://[::1]:99999/"},
             std::wstring_view{L"file:///C:/Users/Public/readme.txt"},
             std::wstring_view{L"\\\\127.0.0.1\\share\\marker.bat"},
             std::wstring_view{L"\\\\127.0.0.1\\share\\app.exe"},
             std::wstring_view{L"\\\\server\\share\\readme.txt"},
             std::wstring_view{L"//server/share/a"},
             std::wstring_view{L"\\\\?\\C:\\Users\\Public\\readme.txt"},
             std::wstring_view{L"\\\\?\\UNC\\127.0.0.1\\share\\readme.txt"},
             std::wstring_view{L"\\\\.\\PhysicalDrive0"},
             std::wstring_view{L"//?/C:/Users/Public/readme.txt"},
             std::wstring_view{L"//./pipe/test"},
             std::wstring_view{L"relative\\path.txt"},
             std::wstring_view{L"..\\readme.txt"},
             std::wstring_view{L"C:\\Users\\..\\Windows\\win.ini"},
             std::wstring_view{L"C:\\Users\\Public\\a.txt:evil.exe"},
             std::wstring_view{L"C:\\Users\\Public\\a.txt:stream"},
             std::wstring_view{L"C:\\Users\\Public\\marker.bat."},
             std::wstring_view{L"C:\\Users\\Public\\marker.bat.."},
             std::wstring_view{L"C:\\Users\\Public\\marker.exe."},
             std::wstring_view{L"C:\\Users\\Public\\marker.exe "},
             std::wstring_view{L"C:\\Users\\Public\\marker.lnk."},
             std::wstring_view{L" C:\\Users\\Public\\readme.txt"},
             std::wstring_view{L"C:\\Users\\Public\\a\x01.txt"},
             std::wstring_view{L"C:\\Users\\Public\\a\x7f.txt"},
             std::wstring_view{L"C:\\Users\\Public\\marker.BAT"},
             std::wstring_view{L"C:\\Users\\Public\\run.cmd"},
             std::wstring_view{L"C:\\Users\\Public\\run.ps1"},
             std::wstring_view{L"C:\\Users\\Public\\run.vbs"},
             std::wstring_view{L"C:\\Users\\Public\\run.vbe"},
             std::wstring_view{L"C:\\Users\\Public\\run.js"},
             std::wstring_view{L"C:\\Users\\Public\\run.jse"},
             std::wstring_view{L"C:\\Users\\Public\\run.wsf"},
             std::wstring_view{L"C:\\Users\\Public\\run.wsh"},
             std::wstring_view{L"C:\\Users\\Public\\run.hta"},
             std::wstring_view{L"C:\\Users\\Public\\run.scr"},
             std::wstring_view{L"C:\\Users\\Public\\run.pif"},
             std::wstring_view{L"C:\\Users\\Public\\run.com"},
             std::wstring_view{L"C:\\Users\\Public\\run.msi"},
             std::wstring_view{L"C:\\Users\\Public\\run.msp"},
             std::wstring_view{L"C:\\Users\\Public\\run.msc"},
             std::wstring_view{L"C:\\Users\\Public\\run.cpl"},
             std::wstring_view{L"C:\\Users\\Public\\run.reg"},
             std::wstring_view{L"C:\\Users\\Public\\run.jar"},
             std::wstring_view{L"C:\\Users\\Public\\run.py"},
             std::wstring_view{L"C:\\Users\\Public\\run.pyw"},
             std::wstring_view{L"C:\\Users\\Public\\run.sh"},
             std::wstring_view{L"C:\\Users\\Public\\run.url"},
             std::wstring_view{L"C:\\Users\\Public\\run.inf"},
             std::wstring_view{L"C:\\Users\\Public\\run.scf"},
             std::wstring_view{L"C:\\Users\\Public\\run.library-ms"},
             std::wstring_view{nulPath},
         }) {
        expect(!isSafeWidgetTarget(badTarget), "unsafe widget target rejected");
    }

    // appFolder pipe-delimited item parsing (1, 2, 3 segments & invalid forms)
    {
        auto one = parseAppFolderItem(L"C:\\Windows\\explorer.exe");
        expect(one.has_value() && one->name.empty() && one->target == L"C:\\Windows\\explorer.exe" && one->icon.empty() &&
               isSafeWidgetTarget(one->target), "appFolder 1-segment item");

        auto two = parseAppFolderItem(L"Explorer|C:\\Windows\\explorer.exe");
        expect(two.has_value() && two->name == L"Explorer" && two->target == L"C:\\Windows\\explorer.exe" && two->icon.empty() &&
               isSafeWidgetTarget(two->target), "appFolder 2-segment item");

        auto three = parseAppFolderItem(L"图标|C:\\Tools\\应用.lnk|C:\\Images\\图标.png");
        expect(three.has_value() && three->name == L"图标" && three->target == L"C:\\Tools\\应用.lnk" &&
               three->icon == L"C:\\Images\\图标.png" && isSafeWidgetTarget(three->target) && isSafeLocalPath(three->icon),
               "appFolder 3-segment item");

        const std::wstring nulItem(L"Explorer|C:\\Windows\\explorer.exe\0bad", 37);
        for (std::wstring_view badItem : {
                 std::wstring_view{L""},
                 std::wstring_view{L"   "},
                 std::wstring_view{L"Explorer|"},
                 std::wstring_view{L"Explorer| |C:\\Images\\图标.png"},
                 std::wstring_view{L"A|B|C|D"},
                 std::wstring_view{L"Explorer|C:\\Windows\\explorer.exe\n"},
                 std::wstring_view{nulItem},
             }) {
            expect(!parseAppFolderItem(badItem).has_value(), "malformed appFolder item rejected");
        }

        auto badIcon = parseAppFolderItem(L"图标|C:\\Tools\\应用.lnk|C:\\Windows\\explorer.exe");
        expect(badIcon.has_value() && !isSafeLocalPath(badIcon->icon), "appFolder icon rejects .exe");

        auto badScript = parseAppFolderItem(L"脚本|C:\\Users\\Public\\run.ps1");
        expect(badScript.has_value() && !isSafeWidgetTarget(badScript->target), "appFolder target rejects .ps1");
    }

    // Integration check on Extensions::display (apiDisplaySet)
    Extensions ext;
    Object reply;
    for (auto badLink : {L"C:\\Windows\\System32\\notepad.exe", L"C:\\Users\\Public\\marker.bat",
                         L"C:\\Users\\Public\\marker.hta", L"\\\\127.0.0.1\\share\\x", L"http://dotisle.app",
                         L"https://[::1]garbage/", L"https://[::1]:99999/"}) {
        Object args;
        args.SetNamedValue(L"id", str(L"sec.test"));
        args.SetNamedValue(L"title", str(L"Security"));
        args.SetNamedValue(L"link", str(badLink));
        bool rejected = false;
        try { ext.display(L"apiDisplaySet", args, reply); } catch (const wchar_t*) { rejected = true; }
        expect(rejected, "apiDisplaySet rejected unsafe link");
    }
    for (auto okLink : {L"https://dotisle.app", L"https://[::1]:8443/docs", L"mailto:support@dotisle.app"}) {
        Object args;
        args.SetNamedValue(L"id", str(L"sec.ok"));
        args.SetNamedValue(L"title", str(L"Security OK"));
        args.SetNamedValue(L"link", str(okLink));
        ext.display(L"apiDisplaySet", args, reply);
        expect(ext.displayLink(L"sec.ok") == okLink, "apiDisplaySet accepted safe link");
    }

    // Integration check: Model::dispatch must reject generic update overwriting DesktopWidgets / OverviewWidgets
    // and enforce validateWidgetConfig on widgetAdd (allowing launcher .exe/.lnk & appFolder 1/2/3-segment items, rejecting scripts/UNC/bad icons)
    {
        Settings server;
        server.name = L"LyricIsland.Settings.test.security";
        server.inputReady.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        server.wake.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        auto host = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        expect(host != nullptr, "security model host");
        Model model(server, host);
        for (auto blockedKey : {L"DesktopWidgets", L"OverviewWidgets"}) {
            Object payload;
            payload.SetNamedValue(L"key", str(blockedKey));
            payload.SetNamedValue(L"value", Array::Parse(LR"([{"id":"bypass","kind":"launcher","config":{"target":"\\\\127.0.0.1\\share\\marker.bat"}}])"));
            Object res;
            bool rejected = false;
            try { model.dispatch(L"update", payload, res); } catch (const wchar_t*) { rejected = true; }
            expect(rejected, "generic update rejected widget array overwrite");
        }
        {
            Object res;
            model.dispatch(L"widgetAdd", Object::Parse(LR"({"kind":"launcher","config":{"target":"C:\\Windows\\explorer.exe"}})"), res);
            model.dispatch(L"widgetAdd", Object::Parse(LR"({"kind":"appFolder","config":{"items":["C:\\Windows\\explorer.exe","Explorer|C:\\Windows\\explorer.exe","图标|C:\\Tools\\应用.lnk|C:\\Images\\图标.png"]}})"), res);
        }
        for (auto badWidgetJson : {
                 LR"({"kind":"launcher","config":{"target":"C:\\Users\\Public\\marker.bat"}})",
                 LR"({"kind":"launcher","config":{"target":"\\\\127.0.0.1\\share\\app.exe"}})",
                 LR"({"kind":"photoFrame","config":{"folder":"C:\\Windows\\explorer.exe"}})",
                 LR"({"kind":"appFolder","config":{"items":["脚本|C:\\Users\\Public\\run.ps1"]}})",
                 LR"({"kind":"appFolder","config":{"items":["图标|C:\\Tools\\应用.lnk|C:\\Windows\\explorer.exe"]}})",
             }) {
            Object res;
            bool rejected = false;
            try { model.dispatch(L"widgetAdd", Object::Parse(badWidgetJson), res); } catch (const wchar_t*) { rejected = true; }
            expect(rejected, "widgetAdd rejected unsafe widget config");
        }
        DestroyWindow(host);
    }
}

int main() {
    winrt::init_apartment();
    try {
        checkAbi();
        checkWidgetTargetSecurity();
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
    } catch (const std::exception& error) { std::fprintf(stderr,"%s\n",error.what()); return 1; }
      catch (const winrt::hresult_error& error) { std::fprintf(stderr,"%s\n",winrt::to_string(error.message()).c_str()); return 1; }
      catch (const wchar_t* error) { std::fwprintf(stderr,L"%ls\n",error); return 1; }
    winrt::uninit_apartment();
}
