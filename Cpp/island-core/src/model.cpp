#include "model.h"
#include "displays.h"
#include "sources.h"

namespace island {
static std::optional<std::array<double,4>> curveOf(const IJsonValue& value) {
    if (!value || value.ValueType()==JsonValueType::Null) return {};
    auto points = value.GetArray();
    std::array<double,4> curve{};
    require(points.Size()==curve.size(),L"曲线需要四个控制点坐标");
    for (unsigned index=0; index<curve.size(); ++index) {
        double point = points.GetNumberAt(index);
        require(point>=0 && point<=1,L"曲线坐标须在 0 和 1 之间");
        curve[index] = point;
    }
    return curve;
}

static void validateOrder(const Array& order) {
    constexpr View modules[]{L"music",L"devices",L"verification",L"focus",L"quota"};
    require(order.Size()==std::size(modules),L"模块顺序无效");
    for (auto id : modules) {
        bool found = false;
        for (auto item : order) if (item.GetString()==id) found = true;
        require(found,L"模块缺失或重复");
    }
}

static void validateProgress(View key,View name) {
    constexpr View bars[]{L"Normal",L"Wavy",L"Rounded",L"Thin",L"Thick",L"Gradient",L"Segmented",L"Dots"};
    constexpr View thumbs[]{L"Default",L"Circle",L"Square",L"Pill",L"Diamond",L"Flower",L"Heart",L"Cookie",L"Puffy",L"Clover",L"Clover8",L"Gem",L"Triangle",L"Pentagon",L"Cookie12",L"Clam"};
    if (key==L"ProgressBarStyle") require(std::ranges::find(bars,name)!=std::end(bars),L"进度样式无效");
    else require(std::ranges::find(thumbs,name)!=std::end(thumbs),L"滑块样式无效");
}

static View transportTheme(View name) {
    if (name==L"Ripple") return L"Reef";
    if (name==L"Glaze") return L"Mist";
    constexpr View themes[]{L"Reef",L"Sand",L"Mist",L"InkIsle",L"Tide",L"Whitespace",L"Halo",L"Layered"};
    auto found = std::ranges::find(themes,name);
    require(found!=std::end(themes),L"播放控件主题无效");
    return *found;
}

static void validateLayout(const Object& layout) {
    layoutGeometry(layout,14);
    validateProgress(L"ProgressBarStyle",field(layout,L"barStyle"));
    validateProgress(L"ProgressBarThumb",field(layout,L"thumbStyle"));
    layout.GetNamedBoolean(L"thumbEnabled");
    layout.GetNamedBoolean(L"thumbSpin");
    transportTheme(field(layout,L"transportTheme"));
}

static Array mediaList(View key,const Array& input) {
    Array output;
    bool folders = key==L"LocalFolders";
    size_t limit = folders ? 32767 : key==L"SelectedSources" ? 64 : 256;
    require(input.Size()<=32,L"最多可配置 32 项");
    for (auto entry : input) {
        auto item = clean(Text(entry.GetString()),limit);
        require(!item.empty() && item.size()<=limit,L"媒体来源或文件夹无效");
        if (folders) {
            Path path(item);
            require(path.is_absolute() && path.root_name().native().size()==2 && item[1]==L':' && item.find(L':',2)==Text::npos,L"请输入本地歌词目录的绝对路径");
        }
        bool seen = false;
        for (auto existing : output) if (!_wcsicmp(existing.GetString().c_str(),item.c_str())) { seen = true; break; }
        if (!seen) output.Append(str(item));
    }
    return output;
}

static void migrateMedia(const Object& config) {
    if (config.HasKey(L"AllowedSources")) {
        auto allowed = config.GetNamedArray(L"AllowedSources");
        Array ignored;
        for (auto id : {L"Netease",L"QQMusic",L"Kugou",L"Kuwo",L"Spotify",L"Foobar2000",L"MusicBee",L"AIMP",L"Browser"}) {
            bool found = false;
            for (auto player : allowed) if (!_wcsicmp(player.GetString().c_str(),id)) { found = true; break; }
            if (!found) ignored.Append(str(id));
        }
        config.SetNamedValue(L"IgnoredSources",ignored);
        config.Remove(L"AllowedSources");
        config.SetNamedValue(L"PlayerFilterVersion",num(2));
    }
    for (auto key : {L"SelectedSources",L"IgnoredSources",L"LocalFolders"})
        config.SetNamedValue(key,mediaList(key,config.GetNamedArray(key)));
}

static std::shared_ptr<const MediaPolicy> policyOf(const Object& config) {
    auto policy = std::make_shared<MediaPolicy>();
    policy->browser = config.GetNamedBoolean(L"BrowserMediaEnabled");
    policy->selectedOnly = field(config,L"PlayerResponseMode")==L"Selected";
    for (auto entry : config.GetNamedArray(L"SelectedSources")) policy->selected.emplace_back(entry.GetString());
    for (auto entry : config.GetNamedArray(L"IgnoredSources")) policy->ignored.emplace_back(entry.GetString());
    for (auto entry : config.GetNamedArray(L"LocalFolders")) policy->folders.emplace_back(entry.GetString());
    return policy;
}

static Object defaults() {
    auto result = Object::Parse(LR"({
        "Animation":true,"HoverExpand":false,"AlwaysOnTop":true,"HideWhenPaused":true,
        "ClickAnywhereExpand":true,"CompactTranslation":true,"ChineseTwoLine":true,
        "AutoCompactWidth":true,"CompactWidth":260,"AutoCompactMaxWidth":420,
        "PlayerResponseMode":"All","IgnoredSources":["Browser"],"LocalFolders":[],
        "SelectedSources":["Netease","QQMusic","Kugou","Kuwo","SodaMusic","Spotify","AppleMusic","YouTubeMusic","PotPlayer","Foobar2000","MusicBee","AIMP","SaltPlayer","LXMusic","MusicFree","Cider","YesPlayMusic"],
        "Display":"","Floating":false,"SwipeActivities":true,"TopFraction":0.015,
        "AppEntryRemindersEnabled":false,"AppUsageRemindersEnabled":false,
        "IslandSizeMode":"Classic","IslandModuleOrder":null,"VerificationCodeEnabled":true,
        "TransportTheme":"Layered","ProgressBarStyle":"Normal","ProgressBarThumb":"Pill","ProgressBarThumbEnabled":false,"ProgressBarThumbSpin":false,
        "Translation":true,"WordHighlight":true,"LyricProgressColor":"#DDF6FF","FontSize":14,
        "HideIslandWhenFullscreen":true,"IslandKeepVisibleEnabled":false,"IslandResidentShowTime":true,
        "IslandOpacity":100,"CenterX":0.5,"ProgressBarGlow":true,"BrowserMediaEnabled":false,"OffsetMilliseconds":0,
        "TodoIslandEnabled":true,"TodoRemindersEnabled":true,"TodoDefaultColor":"#F3D79B",
        "QuickReminderHotkey":"",
        "FocusPauseOnLock":false,"FocusCountUp":false,"SettingsTheme":"System","ControlCenterStartPage":"overview",
        "SettingsLightAccentColor":"#2563EB","SettingsDarkAccentColor":"#6EA8FF","ControlCenterMonetEnabled":true,
        "ControlCenterDynamicColorEnabled":false,"ControlCenterColorSource":"Content","ControlCenterCustomColor":"#9ABFE8",
        "NotificationsEnabled":true,"PauseNotifications":false,"DeviceRemindersEnabled":true,"DeviceDisconnectRemindersEnabled":true,
        "HeadphoneConnectionRemindersEnabled":true,"SpeakerConnectionRemindersEnabled":true,"GamepadConnectionRemindersEnabled":true,
        "MouseConnectionRemindersEnabled":false,"KeyboardConnectionRemindersEnabled":false,
        "NotificationHistoryEnabled":true,"NotificationHistoryDays":7,"NotificationWhitelistEnabled":false,"NotificationBlacklistEnabled":false,
        "NotificationAllowedApps":["QQNT","QQ"],"NotificationBlockedApps":[],
        "IslandTopGap":3,"IslandDualSatellite":true,"Motion":{"Radius":30,"Duration":480,"CollapseDuration":440,"Spring":{"Stiffness":380,"Damping":28,"Mass":0.8}},
        "SystemStateHintPlacement":"Island","SystemStateHintsEnabled":true,"CapsLockHintEnabled":true,"NumLockHintEnabled":true,"MicrophoneMuteHintEnabled":true,"TouchpadHintEnabled":true,
        "WorkflowModules":[{"id":"builtin-thinking","name":"整理思路","minutes":5,"kind":0},{"id":"builtin-focus","name":"专注","minutes":25,"kind":1},
        {"id":"builtin-rest","name":"休息","minutes":5,"kind":2},{"id":"builtin-review","name":"复盘","minutes":10,"kind":3},
        {"id":"builtin-move","name":"活动一下","minutes":3,"kind":4},{"id":"builtin-custom","name":"自定义","minutes":10,"kind":5}]
    })");
    result.SetNamedValue(L"MusicCustomLayout",defaultLayout());
    Sounds::defaults(result);
    return result;
}

Model::Model(Settings& settings,HWND host) : server(settings),window(host),config(defaults()) {
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr,exe,ARRAYSIZE(exe));
    center = Path(exe).parent_path()/L"LyricIsland.Center.exe";
    if (server.media || (server.name.starts_with(L"LyricIsland.Settings.test.cpp.") && !environment(L"DOTISLE_TEST_STORE").empty())) directory = server.data;
    if (!directory.empty()) {
        try {
            auto file = directory/L"settings.json";
            if (std::filesystem::exists(file)) {
                auto stored = Object::Parse(readJson(file));
                for (auto pair : stored) {
                    if (pair.Value().ValueType()==JsonValueType::Null && View(pair.Key()).ends_with(L"SoundSource")) continue;
                    if (pair.Key()==L"IslandModuleOrder") {
                        if (pair.Value().ValueType()!=JsonValueType::Null) validateOrder(pair.Value().GetArray());
                    } else if (config.HasKey(pair.Key())) require(config.Lookup(pair.Key()).ValueType()==pair.Value().ValueType(),L"设置类型错误");
                    config.SetNamedValue(pair.Key(),pair.Value());
                }
                Sounds::migrate(config,stored);
                migrateMedia(config);
                auto motion = config.GetNamedObject(L"Motion");
                config.SetNamedValue(L"TransportTheme",str(transportTheme(field(config,L"TransportTheme"))));
                validateLayout(config.GetNamedObject(L"MusicCustomLayout"));
                curveOf(motion.TryLookup(L"Curve"));
                auto spring = motion.GetNamedObject(L"Spring",Object{});
                for (auto key : {L"Radius",L"Duration",L"CollapseDuration"}) if (motion.HasKey(key)) motion.GetNamedNumber(key);
                for (auto key : {L"Stiffness",L"Damping",L"Mass"}) if (spring.HasKey(key)) spring.GetNamedNumber(key);
            }
        } catch (...) {
            invalidSettings = true;
            config = defaults();
            error = L"settings.json 读取失败，原文件已保留";
        }
    }
    server.mediaPolicy.store(policyOf(config));
    if (server.media && !testPipe()) {
        try { binding.change(Shortcut::parse(field(config,L"QuickReminderHotkey"))); }
        catch (const wchar_t* message) { error = message; }
    }
    focus.load(directory);
    tasks.load(directory);
    stats.load(directory,tasks.today);
    automation.load(directory,tasks.today);
    if (!stats.error.empty()) error = stats.error;
    notifications.load(directory,static_cast<unsigned>(std::clamp(config.GetNamedNumber(L"NotificationHistoryDays"),1.,30.)));
    nextPrune = GetTickCount64()+3600000;
    refreshDisplays();
    publish();
}

void Model::refreshDisplays() {
    monitors.Clear();
    for (auto& screen : displays()) {
        Object item;
        item.SetNamedValue(L"device",str(screen.device));
        item.SetNamedValue(L"id",str(screen.id));
        item.SetNamedValue(L"label",str(screen.label));
        item.SetNamedValue(L"dpi",num(screen.dpi));
        item.SetNamedValue(L"primary",flag(screen.primary));
        monitors.Append(item);
    }
    SetEvent(server.wake.value);
}

void Model::rememberPosition() {
    require(!invalidSettings && config.GetNamedBoolean(L"Floating"),L"悬浮位置不可保存");
    RECT rect{};
    if (!GetWindowRect(window,&rect)) return;
    auto monitor = MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
    for (const auto& screen : displays()) if (screen.handle==monitor) {
        auto area = screen.area;
        double scale = screen.dpi/96.;
        double horizontal = ((rect.left+rect.right)*0.5-area.left)/(area.right-area.left);
        double upper = (rect.top-area.top+24*scale)/std::max(1.,area.bottom-area.top-40*scale);
        auto next = Object::Parse(config.Stringify());
        next.SetNamedValue(L"Display",str(screen.id));
        next.SetNamedValue(L"CenterX",num(std::clamp(horizontal,0.05,0.95)));
        next.SetNamedValue(L"TopFraction",num(std::clamp(upper,0.,0.95)));
        if (!directory.empty()) saveJson(directory/L"settings.json",next);
        config = next;
        centerSettings = nullptr;
        publish();
        return;
    }
}

bool Model::configure(View command,const Object& value) {
    require(!invalidSettings,L"设置文件异常，原文件已保留");
    centerSettings = nullptr;
    auto base = defaults();
    auto next = Object::Parse(config.Stringify());
    if (command==L"update" && field(value,L"key")==L"QuickReminderHotkey") {
        auto shortcut = Shortcut::parse(value.GetNamedString(L"value"));
        next.SetNamedValue(L"QuickReminderHotkey",str(shortcut.label));
        bool bound = binding.active();
        if (server.media && !testPipe()) binding.change(std::move(shortcut));
        try { if (!directory.empty()) saveJson(directory/L"settings.json",next); }
        catch (...) {
            binding.change(bound ? Shortcut::parse(field(config,L"QuickReminderHotkey")) : Shortcut{});
            throw;
        }
        config = next;
        return false;
    }
    if (Sounds::change(next,command,value)) {
        if (!directory.empty()) saveJson(directory/L"settings.json",next);
        sounds.poll(false);
        config = next;
        return false;
    }
    if (command==L"resetAppearance") {
        next.SetNamedValue(L"Floating",flag(false));
        next.SetNamedValue(L"FontSize",num(14));
        next.SetNamedValue(L"CompactWidth",num(260));
    } else if (command==L"resetSettingsColors") {
        for (auto key : {L"SettingsLightAccentColor",L"SettingsDarkAccentColor",L"ControlCenterCustomColor"}) next.SetNamedValue(key,base.Lookup(key));
    } else if (command==L"resetMotion") {
        next.SetNamedValue(L"Motion",base.Lookup(L"Motion"));
    } else if (command==L"toggleNotifications") {
        if (!config.GetNamedBoolean(L"NotificationsEnabled")) next.SetNamedValue(L"NotificationsEnabled",flag(true));
        else next.SetNamedValue(L"PauseNotifications",flag(!config.GetNamedBoolean(L"PauseNotifications")));
    } else {
        auto key = field(value,L"key");
        auto data = value.Lookup(L"value");
        bool motion = key.starts_with(L"Motion") || key.starts_with(L"Spring");
        require(motion || key==L"IslandModuleOrder" || (key!=L"SoundLibraryVersion" && base.HasKey(key) && base.Lookup(key).ValueType()==data.ValueType()),L"不支持的设置或类型错误");
        if (key==L"IslandModuleOrder") validateOrder(data.GetArray());
        else if (key==L"PlayerResponseMode") require(data.GetString()==L"All" || data.GetString()==L"Selected",L"播放器响应范围无效");
        else if (key==L"SelectedSources" || key==L"IgnoredSources" || key==L"LocalFolders") {
            data = mediaList(key,data.GetArray());
            if (key==L"LocalFolders") next.SetNamedValue(L"LocalFoldersConfigured",flag(true));
        }
        else if (key==L"Display") data = str(clean(Text(data.GetString()),256));
        else if (key==L"TransportTheme") data = str(transportTheme(data.GetString()));
        else if (key==L"MusicCustomLayout") validateLayout(data.GetObject());
        else if (key==L"IslandSizeMode") require(data.GetString()==L"Classic" || data.GetString()==L"Mini",L"岛屿形态无效");
        else if (key==L"SystemStateHintPlacement") require(data.GetString()==L"Island" || data.GetString()==L"Bottom",L"系统状态提示位置无效");
        else if (key==L"ProgressBarThumb" || key==L"ProgressBarStyle") validateProgress(key,data.GetString());
        else if (key==L"MotionCurve") {
            curveOf(data);
            next.GetNamedObject(L"Motion").SetNamedValue(L"Curve",data);
        } else if (motion) {
            const struct { View name; double low,high; } ranges[]{
                {L"MotionRadius",8,48},{L"MotionDuration",250,1200},{L"MotionCollapseDuration",150,700},
                {L"SpringStiffness",100,1000},{L"SpringMass",0.3,2},{L"SpringDamping",10,80}};
            auto match = std::ranges::find_if(ranges,[&](auto& item){return item.name==key;});
            require(match!=std::end(ranges) && data.GetNumber()>=match->low && data.GetNumber()<=match->high,L"动画参数无效");
            auto options = next.GetNamedObject(L"Motion");
            if (key.starts_with(L"Spring")) {
                auto spring = options.GetNamedObject(L"Spring",Object{});
                spring.SetNamedValue(key.substr(6),data);
                options.SetNamedValue(L"Spring",spring);
            } else options.SetNamedValue(key.substr(6),data);
        } else if (key==L"NotificationAllowedApps" || key==L"NotificationBlockedApps") {
            auto apps = data.GetArray();
            require(apps.Size()<=256,L"应用列表过长");
            for (unsigned index=0; index<apps.Size(); ++index) {
                auto id = clean(Text(apps.GetStringAt(index)),300);
                require(!id.empty(),L"应用标识不能为空");
                apps.SetAt(index,str(id));
            }
        } else if (key==L"NotificationHistoryDays") {
            integer(value,L"value",7,1,30);
        } else if (key==L"SettingsTheme") {
            auto theme = field(value,L"value");
            require(theme==L"Light" || theme==L"Dark" || theme==L"System",L"主题无效");
        } else if (key==L"WorkflowModules") {
            auto modules = data.GetArray();
            require(modules.Size()<=24,L"最多保存 24 个模块");
            for (unsigned index=0; index<modules.Size(); ++index) {
                auto item = modules.GetObjectAt(index);
                auto id = field(item,L"id");
                require(!id.empty() && locate(modules,id)==index && !clean(field(item,L"name"),40).empty() &&
                    integer(item,L"minutes",0,1,240) && integer(item,L"kind",6,0,5)<6,L"流程模块无效");
            }
        } else if (key.ends_with(L"Color")) {
            auto color = field(value,L"value");
            require(color.size()==7 && color[0]==L'#' && color.find_first_not_of(L"0123456789abcdefABCDEF",1)==Text::npos,L"颜色无效");
        } else if (key==L"CenterX" || key==L"TopFraction") require(data.GetNumber()>=0 && data.GetNumber()<=1,L"无效位置");
        else if (key==L"IslandTopGap") require(data.GetNumber()>=0 && data.GetNumber()<=24,L"无效间距");
        else if (key==L"IslandOpacity") require(data.GetNumber()>=25 && data.GetNumber()<=100,L"无效透明度");
        else if (key==L"FontSize") require(data.GetNumber()>=11 && data.GetNumber()<=20,L"无效字号");
        else if (key==L"CompactWidth" || key==L"AutoCompactMaxWidth") require(data.GetNumber()>=140 && data.GetNumber()<=480,L"胶囊宽度须在 140 和 480 之间");
        else if (key==L"OffsetMilliseconds") require(std::abs(data.GetNumber())<=5000,L"偏移量过大");
        if (!motion) next.SetNamedValue(key,data);
        auto layout = next.GetNamedObject(L"MusicCustomLayout");
        constexpr std::pair<View,View> styles[]{{L"TransportTheme",L"transportTheme"},{L"ProgressBarStyle",L"barStyle"},{L"ProgressBarThumb",L"thumbStyle"},
            {L"ProgressBarThumbEnabled",L"thumbEnabled"},{L"ProgressBarThumbSpin",L"thumbSpin"}};
        for (auto [setting,member] : styles) {
            if (key==setting) layout.SetNamedValue(member,data);
            if (key==L"MusicCustomLayout" && layout.GetNamedBoolean(L"enabled"))
                next.SetNamedValue(setting,setting==L"TransportTheme" ? str(transportTheme(field(layout,member))) : layout.Lookup(member));
        }
        constexpr View aliases[]{L"SystemStateHintsEnabled",L"CapsLockHintEnabled",L"NumLockHintEnabled",L"MicrophoneMuteHintEnabled",L"TouchpadHintEnabled"};
        if (std::ranges::find(aliases,key)!=std::end(aliases)) for (auto alias : aliases) next.SetNamedValue(alias,data);
    }
    bool resetRules = next.GetNamedBoolean(L"AppEntryRemindersEnabled")!=config.GetNamedBoolean(L"AppEntryRemindersEnabled") ||
        next.GetNamedBoolean(L"AppUsageRemindersEnabled")!=config.GetNamedBoolean(L"AppUsageRemindersEnabled") ||
        next.GetNamedBoolean(L"PauseNotifications")!=config.GetNamedBoolean(L"PauseNotifications");
    if (resetRules) automation.flush();
    if (!directory.empty()) saveJson(directory/L"settings.json",next);
    if (noticeKind==L"osdPreview" && field(config,L"SystemStateHintPlacement")!=field(next,L"SystemStateHintPlacement")) noticeUntil = 0;
    auto setting = field(value,L"key");
    if ((setting.starts_with(L"Notification") && !setting.starts_with(L"NotificationHistory")) || next.GetNamedBoolean(L"NotificationsEnabled")!=config.GetNamedBoolean(L"NotificationsEnabled") ||
        next.GetNamedBoolean(L"PauseNotifications")!=config.GetNamedBoolean(L"PauseNotifications")) {
        notifications.stop();
        if (noticeKind==L"notice" || noticeKind==L"notificationPreview") noticeUntil = 0;
    }
    if (setting==L"DeviceRemindersEnabled" || setting==L"TodoRemindersEnabled" || setting==L"NotificationsEnabled") sounds.poll(false);
    if (setting==L"SelectedSources" || setting==L"IgnoredSources" || setting==L"PlayerResponseMode" || setting==L"BrowserMediaEnabled" || setting==L"LocalFolders") {
        auto policy = policyOf(next);
        if (*policy!=*server.mediaPolicy.load()) server.mediaPolicy.store(std::move(policy));
        config = next;
        return false;
    }
    if (setting.ends_with(L"ConnectionRemindersEnabled") || setting==L"DeviceRemindersEnabled" || setting==L"DeviceDisconnectRemindersEnabled" ||
        next.GetNamedBoolean(L"PauseNotifications")!=config.GetNamedBoolean(L"PauseNotifications")) {
        devices.stop();
        if (notice.device!=DeviceKind::none) noticeUntil = 0;
    }
    config = next;
    if (!config.GetNamedBoolean(L"NotificationHistoryEnabled")) for (auto& item : deliveries) item.record = false;
    if (field(value,L"key")==L"NotificationHistoryDays") notifications.prune(integer(config,L"NotificationHistoryDays",7,1,30));
    if (resetRules) {
        automation.stop();
        if (noticeKind==L"rule") noticeUntil = 0;
    }
    if (!config.GetNamedBoolean(L"FocusPauseOnLock")) resume = nullptr;
    if (!config.GetNamedBoolean(L"SystemStateHintsEnabled") || config.GetNamedBoolean(L"PauseNotifications")) {
        if (noticeKind==L"osdPreview") noticeUntil = 0;
        system.poll(false);
    }
    if (config.GetNamedBoolean(L"PauseNotifications") && noticeKind==L"notificationPreview") noticeUntil = 0;
    return true;
}

static Text centerEnvironment(const Settings& server) {
    std::unique_ptr<wchar_t,decltype(&FreeEnvironmentStringsW)> environmentBlock(GetEnvironmentStringsW(),FreeEnvironmentStringsW);
    require(environmentBlock!=nullptr,L"无法读取进程环境");
    std::vector<Text> entries{L"DOTISLE_CENTER_IDLE_EXIT=1",L"LYRICISLAND_NATIVE_DATA="+server.data,L"LYRICISLAND_TEST_PIPE="+server.name};
    for (auto line=environmentBlock.get(); *line; line+=wcslen(line)+1) {
        if (_wcsnicmp(line,L"DOTISLE_CENTER_IDLE_EXIT=",wcslen(L"DOTISLE_CENTER_IDLE_EXIT=")) &&
            _wcsnicmp(line,L"LYRICISLAND_NATIVE_DATA=",wcslen(L"LYRICISLAND_NATIVE_DATA=")) &&
            _wcsnicmp(line,L"LYRICISLAND_TEST_PIPE=",wcslen(L"LYRICISLAND_TEST_PIPE="))) entries.emplace_back(line);
    }
    std::ranges::sort(entries,[](const Text& left,const Text& right){
        return CompareStringOrdinal(left.c_str(),-1,right.c_str(),-1,TRUE)==CSTR_LESS_THAN;
    });
    Text block;
    for (auto& entry : entries) { block+=entry; block.push_back(0); }
    return block;
}

void Model::showCenter(const Object& target) {
    auto page = field(target,L"page",field(config,L"ControlCenterStartPage"));
    auto action = field(target,L"action"), id = field(target,L"id");
    if (!action.empty()) {
        require(action==L"todoEdit" && (id.empty() || locate(tasks.todos.items,id)<tasks.todos.items.Size()),L"目标不存在");
        page = L"todos";
    }
    if (!child.value || WaitForSingleObject(child.value,0)!=WAIT_TIMEOUT) {
        require(std::filesystem::is_regular_file(center),L"缺少 LyricIsland.Center.exe");
        if (child.value) { CloseHandle(child.value); child.value = nullptr; }
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION info{};
        auto command = L"\""+center.wstring()+L"\"";
        auto block = centerEnvironment(server);
        require(CreateProcessW(center.c_str(),command.data(),nullptr,nullptr,FALSE,DETACHED_PROCESS|CREATE_UNICODE_ENVIRONMENT,
            block.data(),center.parent_path().c_str(),&startup,&info)!=FALSE,L"无法打开控制中心");
        CloseHandle(info.hThread);
        child.value = info.hProcess;
    }
    pendingPage = page;
    pendingAction = action.empty() ? Object{nullptr} : target;
    ++pendingId;
}

bool Model::allowAlerts() const {
    return enabled && !server.manual && !server.fullscreen && !server.locked && !config.GetNamedBoolean(L"PauseNotifications");
}

bool Model::testPipe() const {
    return server.name.starts_with(L"LyricIsland.Settings.test.");
}

void Model::track(View kind,const Activity& card) {
    if (!allowAlerts()) return;
    if (deliveries.size()>=16) deliveries.pop_front();
    presenting = ++sequence;
    deliveries.push_back({presenting,Text(kind),card,config.GetNamedBoolean(L"NotificationHistoryEnabled")});
}

void Model::publish(bool animate) {
    if (!allowAlerts()) {
        sounds.poll(false);
        deliveries.clear();
        presenting = 0;
        noticeUntil = 0;
    }
    Activity next, todo;
    auto live = server.live.load();
    next.keepVisible = config.GetNamedBoolean(L"IslandKeepVisibleEnabled");
    next.hidePaused = config.GetNamedBoolean(L"HideWhenPaused");
    bool music = !live || (!live->key.empty() && (live->playing || !next.hidePaused));
    components.clear();
    if (music) components.push_back(L"music");
    running = false;
    for (auto entry : focus.timers.items) {
        auto timer = entry.GetObject();
        components.push_back(L"timer:"+field(timer,L"id"));
        running |= timer.GetNamedBoolean(L"running");
    }
    if (config.GetNamedBoolean(L"TodoIslandEnabled") && tasks.present(todo,preferred)) components.push_back(L"todos");
    if (next.keepVisible && config.GetNamedBoolean(L"IslandResidentShowTime")) components.push_back(L"resident");
    if (config.Lookup(L"IslandModuleOrder").ValueType()==JsonValueType::Array) {
        auto order = config.GetNamedArray(L"IslandModuleOrder");
        auto rank = [&](View id) {
            if (id.starts_with(L"timer:")) id = L"focus";
            for (unsigned index=0; index<order.Size(); ++index) if (order.GetStringAt(index)==id) return index;
            return order.Size();
        };
        std::stable_sort(components.begin(),components.end(),[&](auto& left,auto& right){return rank(left)<rank(right);});
    }
    if (std::ranges::find(components,selected)==components.end()) selected = components.empty() ? L"music" : components.front();
    if (selected==L"todos") next = todo;
    else if (selected.starts_with(L"timer:")) focus.present(focus.timers.items.GetObjectAt(locate(focus.timers.items,selected.substr(6))),next);
    else if (selected==L"resident") {
        next.card = Card::clock;
        next.title = L"本地时间";
        next.value = tasks.now;
        next.detail = tasks.today;
    }
    if (!enabled || server.manual || server.fullscreen || server.locked || GetTickCount64()>=noticeUntil) { noticeKind.clear(); noticeUntil=0; }
    bool bottom = noticeKind==L"osdPreview" && field(config,L"SystemStateHintPlacement")==L"Bottom";
    if (bottom) animate = false;
    if (bottom) {
        auto current = server.bottom.load();
        if (!current || *current!=notice) server.bottom.store(std::make_shared<Activity>(notice));
    } else {
        server.bottom.store(nullptr);
        if (!noticeKind.empty()) next = notice;
    }
    next.enabled = enabled;
    if (!deliveries.empty()) {
        const auto& expected = deliveries.back().card;
        if (expected.card==next.card && expected.id==next.id && expected.title==next.title) next.delivery = presenting;
        else presenting = 0;
    }
    next.topmost = config.GetNamedBoolean(L"AlwaysOnTop");
    next.display = field(config,L"Display");
    next.floating = config.GetNamedBoolean(L"Floating");
    next.swipe = config.GetNamedBoolean(L"SwipeActivities");
    next.topFraction = std::clamp(config.GetNamedNumber(L"TopFraction"),0.,1.);
    next.animation = config.GetNamedBoolean(L"Animation");
    next.hideFullscreen = config.GetNamedBoolean(L"HideIslandWhenFullscreen");
    next.hoverExpand = config.GetNamedBoolean(L"HoverExpand");
    next.clickAnywhere = config.GetNamedBoolean(L"ClickAnywhereExpand");
    next.compactTranslation = config.GetNamedBoolean(L"CompactTranslation");
    next.compactWidth = static_cast<float>(std::clamp(config.GetNamedNumber(L"CompactWidth"),140.,480.));
    next.maxCompact = static_cast<float>(std::clamp(config.GetNamedNumber(L"AutoCompactMaxWidth"),140.,480.));
    next.autoCompact = config.GetNamedBoolean(L"AutoCompactWidth");
    next.hidePaused = config.GetNamedBoolean(L"HideWhenPaused");
    next.keepVisible = config.GetNamedBoolean(L"IslandKeepVisibleEnabled");
    next.mini = field(config,L"IslandSizeMode")==L"Mini";
    next.translation = config.GetNamedBoolean(L"Translation");
    next.wordHighlight = config.GetNamedBoolean(L"WordHighlight");
    next.fontSize = static_cast<float>(std::clamp(config.GetNamedNumber(L"FontSize"),11.,20.));
    auto layout = config.GetNamedObject(L"MusicCustomLayout");
    if (layout.GetNamedBoolean(L"enabled")) {
        auto geometry = layoutGeometry(layout,next.fontSize);
        if (!geometry.preset) next.panel = geometry;
    }
    next.transport = field(config,L"TransportTheme");
    auto color = field(config,L"LyricProgressColor");
    if (color.size()==7 && color.front()==L'#') next.lyricColor = std::wcstoul(color.c_str()+1,nullptr,16)&0xffffff;
    next.style = {field(config,L"ProgressBarStyle"),field(config,L"ProgressBarThumb"),config.GetNamedBoolean(L"ProgressBarThumbEnabled"),
        config.GetNamedBoolean(L"ProgressBarThumbSpin"),config.GetNamedBoolean(L"ProgressBarGlow")};
    next.opacity = static_cast<float>(std::clamp(config.GetNamedNumber(L"IslandOpacity"),10.,100.)/100);
    next.center = static_cast<float>(std::clamp(config.GetNamedNumber(L"CenterX"),0.,1.));
    next.gap = static_cast<float>(std::clamp(config.GetNamedNumber(L"IslandTopGap"),0.,24.));
    auto motion = config.GetNamedObject(L"Motion");
    next.motion.curve = curveOf(motion.TryLookup(L"Curve"));
    auto spring = motion.GetNamedObject(L"Spring",Object{});
    next.radius = static_cast<float>(std::clamp(motion.GetNamedNumber(L"Radius",30),8.,48.));
    next.motion.duration = std::clamp(motion.GetNamedNumber(L"Duration",480),250.,1200.);
    next.motion.collapse = std::clamp(motion.GetNamedNumber(L"CollapseDuration",440),150.,700.);
    next.motion.stiffness = std::clamp(spring.GetNamedNumber(L"Stiffness",380),100.,1000.);
    next.motion.mass = std::clamp(spring.GetNamedNumber(L"Mass",0.8),0.3,2.);
    next.motion.damping = std::clamp(spring.GetNamedNumber(L"Damping",28),10.,80.);
    next.satelliteEnabled = config.GetNamedBoolean(L"IslandDualSatellite");
    if (noticeKind.empty() && components.size()>1) {
        auto index = std::ranges::find(components,selected)-components.begin();
        next.secondary = components[(index+1)%components.size()];
        if (next.satelliteEnabled && !next.mini && next.secondary.starts_with(L"timer:")) {
            auto timer = focus.timers.items.GetObjectAt(locate(focus.timers.items,next.secondary.substr(6)));
            if (timer.GetNamedBoolean(L"running") && next.animation)
                next.secondarySecond = static_cast<unsigned>(std::fmod(timer.GetNamedNumber(L"elapsedMs")/1000.,60.));
        }
    }
    server.osdEnabled = config.GetNamedBoolean(L"SystemStateHintsEnabled") && !config.GetNamedBoolean(L"PauseNotifications");
    server.offset = static_cast<int>(std::clamp(config.GetNamedNumber(L"OffsetMilliseconds"),-60000.,60000.));
    auto previous = server.activity.load();
    if (!previous || *previous!=next || animate) {
        server.activity.store(std::make_shared<Activity>(std::move(next)));
        PostMessageW(window,Settings::changed,animate,0);
        SetEvent(server.wake.value);
    }
}

void Model::snapshot(const Object& state) {
    if (!centerSettings) {
        Object settings;
        for (auto pair : config) settings.SetNamedValue(pair.Key(),pair.Value());
        Text selectedSources;
        auto policy = server.mediaPolicy.load();
        for (const auto& source : policy->selected) {
            if (!selectedSources.empty()) selectedSources+=L';';
            selectedSources+=source;
        }
        settings.SetNamedValue(L"SelectedSources",str(selectedSources));
        centerSettings = settings;
    }
    state.SetNamedValue(L"settings",centerSettings);
    state.SetNamedValue(L"quickHotkey",config.Lookup(L"QuickReminderHotkey"));
    state.SetNamedValue(L"quickHotkeyActive",flag(binding.active()));
    if (testPipe()) state.SetNamedValue(L"mutedCueCount",num(mutedCues));
    state.SetNamedValue(L"displays",monitors);
    state.SetNamedValue(L"islandEnabled",flag(enabled));
    state.SetNamedValue(L"sessionLocked",flag(server.locked));
    auto osd = Object::Parse(LR"({"caps":null,"num":null,"hooked":false})");
    int bits = server.locks.load();
    if (server.osdEnabled && bits>=0) {
        osd.SetNamedValue(L"caps",flag((bits&1)!=0));
        osd.SetNamedValue(L"num",flag((bits&2)!=0));
    }
    osd.SetNamedValue(L"mic",system.microphone ? flag(*system.microphone) : nil());
    osd.SetNamedValue(L"touch",system.touchpad ? flag(*system.touchpad) : nil());
    osd.SetNamedValue(L"micSupported",flag(system.microphone.has_value()));
    osd.SetNamedValue(L"touchSupported",flag(system.touchpad.has_value()));
    state.SetNamedValue(L"systemState",osd);
    stats.snapshot(state);
    state.SetNamedValue(L"appRules",automation.list());
    state.SetNamedValue(L"appRuleError",automation.rules.error.empty() ? nil() : str(automation.rules.error));
    state.SetNamedValue(L"foreground",automation.foreground());
    state.SetNamedValue(L"todos",tasks.list());
    state.SetNamedValue(L"today",str(tasks.today));
    state.SetNamedValue(L"now",str(tasks.now));
    state.SetNamedValue(L"timers",focus.list());
    state.SetNamedValue(L"templates",focus.templates.items);
    state.SetNamedValue(L"focusResume",nil());
    if (resume) state.SetNamedValue(L"focusResume",resume);
    state.SetNamedValue(L"timerError",focus.timers.error.empty() ? nil() : str(focus.timers.error));
    state.SetNamedValue(L"todoError",tasks.todos.error.empty() ? nil() : str(tasks.todos.error));
    state.SetNamedValue(L"workflowTemplateError",focus.templates.error.empty() ? nil() : str(focus.templates.error));
    state.SetNamedValue(L"lastError",error.empty() ? nil() : str(error));
    state.SetNamedValue(L"activeComponent",str(components.empty() ? L"" : selected));
    auto activity = server.activity.load();
    Object geometry;
    geometry.SetNamedValue(L"mini",flag(activity->mini));
    geometry.SetNamedValue(L"satellite",flag(activity->hasSatellite()));
    geometry.SetNamedValue(L"horizontalGestures",flag(activity->swipe));
    state.SetNamedValue(L"islandGeometry",geometry);
    auto live = server.live.load();
    bool music = activity->card==Card::music;
    float nominal = activity->hasSatellite() ? 288.f : 250.f;
    bool measured = music && (live || !activity->autoCompact);
    state.SetNamedValue(L"compactTargetWidth",num(measured ? server.compactTarget.load() : nominal));
    state.SetNamedValue(L"compactWidth",num(measured ? server.compactWidth.load() : nominal));
    state.SetNamedValue(L"compactSecondary",str(music && live && !live->line.empty() && activity->compactTranslation && !activity->mini ? View(live->translation) : View{}));
    state.SetNamedValue(L"compactHeight",num(activity->mini ? 14 : 42));
    Array list;
    for (auto& component : components) list.Append(str(component));
    state.SetNamedValue(L"components",list);
    state.SetNamedValue(L"pendingPage",pendingPage.empty() ? nil() : str(pendingPage));
    state.SetNamedValue(L"pendingRequestId",num(pendingId));
    if (pendingAction) state.SetNamedValue(L"pendingCenterAction",pendingAction);
    state.SetNamedValue(L"centerFrontend",str(std::filesystem::is_regular_file(center) ? L"go" : L"missing"));
    state.SetNamedValue(L"bottomOsdVisible",flag(server.bottomVisible));
    state.SetNamedValue(L"deviceMonitoring",flag(devices.active()));
    state.SetNamedValue(L"deviceVisible",flag(notice.device!=DeviceKind::none && !noticeKind.empty() && server.visible));
    state.SetNamedValue(L"osdVisible",flag(server.bottomVisible || (noticeKind==L"osdPreview" && !server.bottom.load() && server.visible)));
    state.SetNamedValue(L"notificationVisible",flag((noticeKind==L"notificationPreview" || noticeKind==L"notice") && server.visible));
    state.SetNamedValue(L"notificationState",notifications.status());
    state.SetNamedValue(L"notificationHistory",notifications.list());
    auto historyError = notifications.history.error.empty() ? notifications.failure : notifications.history.error;
    state.SetNamedValue(L"historyError",historyError.empty() ? nil() : str(historyError));
    state.SetNamedValue(L"capsuleAlertVisible",flag((noticeKind==L"devicePreview" || noticeKind==L"device") && server.visible));
    auto theme = field(config,L"SettingsTheme");
    DWORD light = 1, size = sizeof(light);
    if (theme==L"System") RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&size);
    state.SetNamedValue(L"settingsDark",flag(theme==L"Dark" || !light));
}

void Model::session(bool lock,const Object& value,const Object& response) {
    require(config.GetNamedBoolean(L"FocusPauseOnLock"),L"锁屏暂停专注已关闭");
    auto next = Array::Parse(focus.timers.items.Stringify());
    if (lock) ++generation;
    else require(!server.locked && resume && value.GetNamedNumber(L"generation",-1)==generation,L"锁屏请求已失效");
    auto reason = std::format(L"lock:{}",generation);
    Array ids, remaining;
    auto requested = lock ? Array{} : value.GetNamedArray(L"ids");
    for (auto entry : next) {
        auto timer = entry.GetObject();
        if (lock) {
            if (field(timer,L"mode")!=L"pomodoro" || field(timer,L"phase")!=L"focus" || !timer.GetNamedBoolean(L"running")) continue;
        } else {
            if (field(timer,L"pauseReason")!=reason) continue;
            bool found = false;
            for (auto id : requested) if (id.GetString()==timer.GetNamedString(L"id")) found = true;
            if (!found) { remaining.Append(timer.Lookup(L"id")); continue; }
        }
        ids.Append(timer.Lookup(L"id"));
        timer.SetNamedValue(L"running",flag(!lock));
        timer.SetNamedValue(L"pauseReason",lock ? str(reason) : nil());
        timer.SetNamedValue(L"revision",num(timer.GetNamedNumber(L"revision")+1));
    }
    require(lock || ids.Size(),L"没有可恢复的专注");
    if (ids.Size()) focus.timers.commit(next);
    if (lock) remaining = ids;
    resume = nullptr;
    if (remaining.Size()) {
        resume = Object{};
        resume.SetNamedValue(L"ids",remaining);
        resume.SetNamedValue(L"generation",num(generation));
        resume.SetNamedValue(L"prompted",flag(false));
    }
    response.SetNamedValue(L"resumed",ids);
    response.SetNamedValue(L"timers",focus.list());
}

void Model::preview(View command,const Object& value) {
    require(enabled && !server.manual && !server.locked && !server.fullscreen,L"灵动岛已暂停提示");
    Activity card;
    card.card = Card::notice;
    auto kind = field(value,L"kind");
    if (command==L"osdPreview") {
        require(server.osdEnabled,L"系统提示已关闭");
        card.title = kind==L"num" ? L"小键盘锁定" : kind==L"mic" ? L"麦克风" : kind==L"touchpad" ? L"触控板" : L"大写锁定";
        bool on = value.GetNamedBoolean(L"on",true);
        card.value = kind==L"mic" ? (on ? L"已静音" : L"已取消静音") : (on ? L"已开启" : L"已关闭");
        card.running = on;
    } else if (command==L"devicePreview") {
        require(config.GetNamedBoolean(L"DeviceRemindersEnabled") && !config.GetNamedBoolean(L"PauseNotifications"),L"设备提醒已关闭");
        card = deviceCard(previewKind(kind),{},value.GetNamedBoolean(L"connected",true));
    } else {
        require(config.GetNamedBoolean(L"NotificationsEnabled") && !config.GetNamedBoolean(L"PauseNotifications"),L"通知已暂停");
        card.title = L"点屿 · 通知预览";
        card.value = tasks.now;
    }
    card.detail = L"模拟提示";
    notice = std::move(card);
    noticeKind = command;
    noticeUntil = GetTickCount64()+3000;
}

void Model::dispatch(View command,const IJsonValue& payload,const Object& response) {
    auto value = payload && payload.ValueType()==JsonValueType::Object ? payload.GetObject() : Object{};
    if (command==L"soundPreview" || command==L"deviceSoundPreview") {
        require(allowAlerts(),L"灵动岛已暂停提示");
        auto category = command==L"deviceSoundPreview" ? L"Device" : value.GetNamedBoolean(L"todo",false) ? L"Todo" : L"Notification";
        sounds.play(config,category,testPipe(),value);
        if (testPipe()) response.SetNamedValue(L"mutedForTest",flag(true));
        return;
    }
    if (command==L"islandPreview" || command==L"playbackProgressPreview" || command==L"musicLayoutPreview") {
        bool bar = command==L"playbackProgressPreview";
        bool layout = command==L"musicLayoutPreview";
        require((layout || bar || server.visible) && !server.manual && !server.fullscreen && !server.locked,L"当前没有可预览的内容");
        auto request = std::make_shared<Settings::Preview>();
        if (layout) {
            validateLayout(value);
            auto sample = std::make_shared<Activity>(*server.activity.load());
            sample->card = Card::music;
            auto geometry = layoutGeometry(value,sample->fontSize);
            sample->panel.reset();
            if (value.GetNamedBoolean(L"enabled")) {
                if (!geometry.preset) sample->panel = geometry;
                sample->transport = transportTheme(field(value,L"transportTheme"));
                sample->style = {field(value,L"barStyle"),field(value,L"thumbStyle"),value.GetNamedBoolean(L"thumbEnabled"),
                    value.GetNamedBoolean(L"thumbSpin"),sample->style.glow};
            }
            request->layout = sample;
            auto live = server.live.load();
            response.SetNamedValue(L"elements",layoutElements(geometry));
            response.SetNamedValue(L"hasTrack",flag(!live || !live->key.empty()));
        }
        if (bar) {
            auto& options = request->progress.emplace();
            options.width = std::clamp(integer(value,L"width",360,0,UINT_MAX),80u,1200u);
            options.ink = integer(value,L"ink",options.ink,0,UINT_MAX)&0xffffff;
            options.rail = integer(value,L"rail",options.rail,0,UINT_MAX)&0xffffff;
            options.animate = value.GetNamedBoolean(L"animate",true);
            options.style = {field(value,L"bar",L"Normal"),field(value,L"thumb",L"Pill"),value.GetNamedBoolean(L"thumbOn",false),
                value.GetNamedBoolean(L"spin",false),value.GetNamedBoolean(L"glow",false)};
            validateProgress(L"ProgressBarStyle",options.style.bar);
            if (options.style.enabled) validateProgress(L"ProgressBarThumb",options.style.thumb);
        }
        request->mini = value.GetNamedBoolean(L"mini",server.activity.load()->mini);
        request->gap = layout ? 0.f : static_cast<float>(std::clamp(value.GetNamedNumber(L"gap",0),0.,24.));
        request->mode = layout ? 2 : integer(value,L"mode",0,0,2);
        auto radius = value.GetNamedNumber(L"radius",server.activity.load()->radius);
        if (request->mode==2) request->radius = static_cast<float>(std::clamp(radius,8.,48.));
        if (request->mode==1) {
            auto current = server.activity.load();
            require(!request->mini && !current->secondary.empty() && value.GetNamedBoolean(L"dual",current->satelliteEnabled),L"当前没有同时活动的卫星岛");
        }
        auto future = request->image.get_future();
        server.preview.store(request);
        require(PostMessageW(window,Settings::previewMessage,0,0) && future.wait_for(std::chrono::seconds(2))==std::future_status::ready,L"预览超时");
        auto png = future.get();
        require(!png.empty(),L"预览不可用");
        response.SetNamedValue(L"width",num(bar ? request->progress->width : layout ? 404 : 480));
        response.SetNamedValue(L"height",num(bar ? 28 : layout ? 168 : 260));
        response.SetNamedValue(L"padding",num(layout ? 20 : 0));
        response.SetNamedValue(L"png",str(png));
        return;
    }
    if (command==L"todos") {
        response.SetNamedValue(L"todos",tasks.list());
        response.SetNamedValue(L"today",str(tasks.today));
        return;
    }
    if (command==L"historyClear") {
        auto kind = field(value,L"kind");
        require(!value.HasKey(L"kind") || value.Lookup(L"kind").ValueType()==JsonValueType::String,L"未知的通知分类");
        notifications.clear(kind);
        for (auto& item : deliveries) if (kind.empty() || item.kind==kind) item.record = false;
        response.SetNamedValue(L"history",notifications.list());
        response.SetNamedValue(L"message",str(L"已清除通知历史"));
        SetEvent(server.wake.value);
        return;
    }
    if (command==L"foregroundInfo") {
        for (auto item : automation.foreground()) response.SetNamedValue(item.Key(),item.Value());
        return;
    }
    if (command==L"appRuleSave" || command==L"appRuleAction" || command==L"appRuleClearUsage") {
        automation.operate(command,value,response);
        if (noticeKind==L"rule" && (notice.id==field(value,L"id") || command==L"appRuleClearUsage")) noticeUntil = 0;
    } else if (command==L"quickReminderPreview" || command==L"quickReminderCommit") {
        tasks.quick(command,value,response);
        if (command==L"quickReminderPreview") return;
        nextReminder = 0;
    } else if (command==L"todoSave" || command==L"todoRestore" || command==L"todoComplete" || command==L"todoDelete" || command==L"todoSnooze") {
        tasks.operate(command,value,response);
        if (command==L"todoSave") preferred = field(response,L"id");
        nextReminder = 0;
    } else if (command==L"timerCreate" || command==L"timerAction" || command==L"timerWorkflowEdit") {
        if (command==L"timerCreate") {
            if (!value.HasKey(L"countUp") && field(value,L"mode")==L"pomodoro") value.SetNamedValue(L"countUp",config.Lookup(L"FocusCountUp"));
            auto index = locate(tasks.todos.items,field(value,L"todoId"));
            if (field(value,L"name").empty() && index<tasks.todos.items.Size()) value.SetNamedValue(L"name",tasks.todos.items.GetObjectAt(index).Lookup(L"title"));
        }
        focus.operate(command,value,response);
        if (command==L"timerCreate") {
            selected = L"timer:"+field(response,L"id");
            enabled = true;
            server.tier = 2;
        }
    } else if (command==L"workflowTemplateSave" || command==L"workflowTemplateDelete") {
        if (command==L"workflowTemplateDelete") value.SetNamedValue(L"id",str(payload.GetString()));
        focus.changeTemplate(command,value,response);
    } else if (command==L"toggleVisibility") enabled = !enabled;
    else if (command==L"expand") { enabled = true; server.tier = 2; }
    else if (command==L"islandSelect" || command==L"islandCycle") {
        publish();
        require(!components.empty(),L"无可用组件");
        if (command==L"islandSelect") {
            Text id(payload.GetString());
            require(std::ranges::find(components,id)!=components.end(),L"组件不存在");
            selected = id;
        } else {
            auto index = std::ranges::find(components,selected)-components.begin();
            auto step = payload && payload.ValueType()==JsonValueType::Number && payload.GetNumber()==-1 ? -1 : 1;
            selected = components[(index+step+components.size())%components.size()];
        }
        enabled = true;
    } else if (command==L"update" || command==L"resetMotion" || command==L"resetAppearance" || command==L"resetSettingsColors" || command==L"toggleNotifications" ||
        command==L"soundSelect" || command==L"resetBuiltinSounds") {
        if (!configure(command,value)) {
            SetEvent(server.wake.value);
            return;
        }
    }
    else if (command==L"settings") showCenter(value);
    else if (command==L"pageSeen") {
        if (value.GetNamedNumber(L"requestId",pendingId)==pendingId) { pendingPage.clear(); pendingAction = nullptr; }
    } else if (command==L"focusResume") session(false,value,response);
    else if (command==L"focusResumeDismiss") resume = nullptr;
    else if (command==L"osdPreview" || command==L"notificationPreview" || command==L"devicePreview") preview(command,value);
    else throw L"当前原生版不支持该命令";
    publish(command!=L"pageSeen" && command!=L"settings");
    SetEvent(server.wake.value);
}

void Model::hotkey() {
    if (binding.pressed() && !server.locked && !server.fullscreen && !server.manual) PostMessageW(window,Settings::quickOpen,0,0);
}

void Model::input() {
    std::deque<Settings::Input> queue;
    {
        std::scoped_lock lock(server.queueLock);
        queue.swap(server.inputs);
    }
    for (const auto& event : queue) {
        try {
            Object value, response;
            if (event.command==L"quickParse" || event.command==L"quickSave") {
                auto reply = std::make_shared<Settings::QuickReply>();
                reply->request = static_cast<unsigned>(event.revision);
                try {
                    require(!server.locked && !server.fullscreen && !server.manual,L"当前无法添加提醒");
                    if (event.command==L"quickParse") {
                        value.SetNamedValue(L"text",str(event.id));
                        dispatch(L"quickReminderPreview",value,response);
                        reply->token = field(response,L"previewToken");
                        reply->message = field(response,L"message")+L" · "+field(response,L"title");
                    } else {
                        value.SetNamedValue(L"previewToken",str(event.id));
                        value.SetNamedValue(L"clientRequestId",str(event.id));
                        dispatch(L"quickReminderCommit",value,response);
                        reply->saved = true;
                    }
                } catch (const wchar_t* message) { reply->message = message; }
                  catch (...) { reply->message = L"提醒操作失败"; }
                server.quickReply.store(reply);
                PostMessageW(window,Settings::quickReady,0,0);
            } else if (event.command==L"delivered") {
                auto item = std::ranges::find_if(deliveries,[&](const auto& pending){return pending.sequence==event.revision && pending.card.id==event.id;});
                if (item!=deliveries.end()) {
                    auto delivered = std::move(*item);
                    deliveries.erase(item);
                    if (presenting==delivered.sequence) presenting = 0;
                    if (allowAlerts() && (server.media || testPipe())) {
                        auto category = delivered.kind==L"device" ? L"Device" : delivered.kind==L"notice" ? L"Notification" : L"Todo";
                        try { if (sounds.play(config,category,testPipe()) && testPipe()) ++mutedCues; }
                        catch (...) { error = L"提示音播放失败"; }
                    }
                    if (delivered.record) notifications.record(delivered.kind,delivered.card,tasks);
                    SetEvent(server.wake.value);
                }
            } else if (event.command==L"lock" || event.command==L"unlock") {
                if (event.command==L"lock" && config.GetNamedBoolean(L"FocusPauseOnLock")) session(true,value,response);
                publish();
            } else if (event.command==L"refresh") publish();
            else if (event.command==L"displays") refreshDisplays();
            else if (event.command==L"placement") rememberPosition();
            else if (event.command==L"caps" || event.command==L"num") {
                if (!enabled || server.manual || !server.osdEnabled || server.locked || server.fullscreen) continue;
                value.SetNamedValue(L"kind",str(event.command));
                value.SetNamedValue(L"on",flag(event.id==L"on"));
                preview(L"osdPreview",value);
                notice.detail = L"系统状态";
                noticeUntil = GetTickCount64()+2500;
                publish(true);
            }
            else if (event.command==L"devicesReset") devices.stop();
            else if (event.command==L"devicesChanged") devices.dirty();
            else if (event.command==L"islandCycle") dispatch(event.command,num(event.revision),response);
            else if (event.command==L"translation") {
                value.SetNamedValue(L"key",str(L"Translation"));
                value.SetNamedValue(L"value",flag(!config.GetNamedBoolean(L"Translation")));
                dispatch(L"update",value,response);
            }
            else if (event.command==L"timerCreate") {
                value.SetNamedValue(L"mode",str(event.id));
                dispatch(event.command,value,response);
            } else if (event.revision>0) {
                value.SetNamedValue(L"id",str(event.id));
                value.SetNamedValue(L"revision",num(event.revision));
                value.SetNamedValue(L"action",str(event.command));
                dispatch(L"timerAction",value,response);
            } else {
                value.SetNamedValue(L"id",str(event.id));
                if (event.command==L"todoSnooze") value.SetNamedValue(L"minutes",num(10));
                dispatch(event.command,value,response);
            }
        } catch (const wchar_t* message) { error = message; }
          catch (...) { error = L"操作失败"; }
    }
}

void Model::flush() {
    if (dirtyTimers && focus.timers.error.empty()) {
        focus.timers.commit(focus.timers.items);
        dirtyTimers = false;
    }
    stats.flush();
    automation.flush();
}

DWORD Model::delay() const {
    return std::min<DWORD>(sounds.active() ? 50 : running || noticeUntil ? 100 : 1000,notifications.delay());
}

void Model::tick() {
    bool allow = allowAlerts();
    sounds.poll(allow);
    auto now = GetTickCount64();
    auto elapsed = now-lastTick;
    double focused = running ? focus.focused(static_cast<double>(elapsed)) : 0;
    std::vector<Activity> transitions;
    bool phase = running && focus.advance(static_cast<double>(elapsed),&transitions);
    dirtyTimers |= running;
    lastTick = now;
    bool minute = tasks.refresh();
    bool changed = phase;
    ULONGLONG awake{};
    QueryUnbiasedInterruptTime(&awake);
    awake /= 10000;
    stats.sample(tasks.today,elapsed,awake,server.locked,focused);
    bool production = server.media && !testPipe();
    if (now>=nextPrune) {
        notifications.prune(static_cast<unsigned>(std::clamp(config.GetNamedNumber(L"NotificationHistoryDays"),1.,30.)));
        nextPrune = now+3600000;
    }
    if (allow && production && config.GetNamedBoolean(L"NotificationsEnabled")) notifications.poll(config,now);
    else notifications.stop();
    devices.poll(window,config,allow && production,now);
    if (allow && !noticeUntil && !transitions.empty()) {
        auto found = std::ranges::find_if(transitions,[&](const auto& item){return selected==L"timer:"+item.id;});
        const auto& card = found==transitions.end() ? transitions.front() : *found;
        selected = L"timer:"+card.id;
        track(L"timer",card);
    }
    if (minute && tasks.today!=automation.date) {
        automation.date = tasks.today;
        automation.usage.Clear();
        automation.dirty = true;
        automation.stop();
    }
    if (!allow) automation.alerts.clear();
    try {
        if (production && !server.locked) automation.poll(tasks,awake,config.GetNamedBoolean(L"AppEntryRemindersEnabled"),config.GetNamedBoolean(L"AppUsageRemindersEnabled"),allow);
        else if (automation.monitoring) automation.stop();
    } catch (...) { error = L"应用提醒写入失败"; }
    if (allow && !phase && !noticeUntil && !automation.alerts.empty()) {
        notice = std::move(automation.alerts.front());
        automation.alerts.pop_front();
        noticeKind = L"rule";
        track(L"automation",notice);
        noticeUntil = now+6500;
        changed = true;
    }
    if (allow && !phase && !noticeUntil && !devices.queue.alerts.empty()) {
        notice = std::move(devices.queue.alerts.front());
        devices.queue.alerts.pop_front();
        noticeKind = L"device";
        noticeUntil = now+3000;
        track(L"device",notice);
        changed = true;
    }
    if (allow && !phase && !noticeUntil && !notifications.queue.empty()) {
        notice = std::move(notifications.queue.front());
        notifications.queue.pop_front();
        notice.value = tasks.now;
        noticeKind = L"notice";
        noticeUntil = now+5000;
        track(L"notice",notice);
        changed = true;
    }
    auto hint = system.poll(production && enabled && !server.manual && server.osdEnabled && !server.locked && !server.fullscreen);
    if (!hint.empty()) {
        notice = Activity{};
        notice.card = Card::notice;
        notice.title = hint==L"mic" ? L"麦克风" : L"触控板";
        notice.running = hint==L"mic" ? *system.microphone : *system.touchpad;
        notice.value = hint==L"mic" ? (*system.microphone ? L"已静音" : L"未静音") : (*system.touchpad ? L"已开启" : L"已关闭");
        notice.detail = L"系统状态";
        noticeKind = L"osdPreview";
        noticeUntil = now+2500;
        changed = true;
    }
    if (phase || now-checkpoint>=30000) {
        checkpoint = now;
        try { flush(); } catch (...) { error = L"活动数据写入失败"; }
    }
    if (now>=nextReminder && config.GetNamedBoolean(L"TodoRemindersEnabled") && allow && !phase && !noticeUntil) {
        nextReminder = now+10000;
        try {
            auto due = tasks.poll();
            if (!due.empty()) {
                preferred = due;
                Activity reminder;
                if (tasks.present(reminder,due)) track(L"todo",reminder);
                if (config.GetNamedBoolean(L"TodoIslandEnabled")) { selected = L"todos"; server.tier = 2; }
                else {
                    tasks.present(notice,due);
                    noticeKind = L"todo";
                    noticeUntil = now+8000;
                }
                changed = true;
            }
        } catch (...) { error = L"待办提醒写入失败"; }
    }
    if (changed || minute || (noticeUntil && now>=noticeUntil) || (running && now-lastPaint>=1000)) {
        lastPaint = now;
        publish(changed);
        if (running || phase) SetEvent(server.wake.value);
    }
}
}
