#include "model.h"
#include "ai_window_focus.h"
#include "calendar_fetch_win32.h"
#include "center_launch.h"
#include "i18n.h"
#include "display_link.h"
#include "widget_target_security.h"
#include "utf8_util.h"
#include <shellapi.h>
#include <shlobj.h>
#include "renderer.h"
#include "media.h"
#include "media_fallback.h"
#include "netease_window.h"
#include "displays.h"
#include "sources.h"
#include "surface_visibility.h"
#include "activation.h"
#include "ole_dnd.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <chrono>
#include <cstring>
#include <format>

namespace island {
#ifdef DOTISLE_VERSION_STR
#define DOTISLE_WIDEN2(x) L##x
#define DOTISLE_WIDEN(x) DOTISLE_WIDEN2(x)
static constexpr const wchar_t* kActiveBuildVersion = DOTISLE_WIDEN(DOTISLE_VERSION_STR);
#else
static constexpr const wchar_t* kActiveBuildVersion = UpdaterService::kCurrentVersion;
#endif

static constexpr wchar_t kDefaultCapabilitiesJson[] =
    LR"({"gsmtc":true,"localLyrics":true,"taskbarMode":true,"wirelessBattery":true,"appActivation":true,"qqTransport":true,"onlineLyrics":true,"favoriteAction":true,"exclusiveAdapters":true,"fileShelf":true,"aiSessions":true,"imAggregator":true,"calendarSync":true,"moduleManagement":false})";

static bool openSafeDisplayLink(View link) {
    const auto resolved = classifyDisplayLink(link);
    if (resolved.kind == DisplayLinkKind::WebUrl) {
        ShellExecuteW(nullptr, L"open", resolved.target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }
    if (resolved.kind == DisplayLinkKind::LocalDirectory) {
        ShellExecuteW(nullptr, L"explore", resolved.target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }
    if (resolved.kind == DisplayLinkKind::LocalFile) {
        if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(resolved.target.c_str())) {
            SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
            ILFree(pidl);
            return true;
        }
    }
    return false;
}

static bool saveCoverPreviewPng(const Artwork& art, const Path& target) {
    if (art.pixels.size() < static_cast<size_t>(Artwork::side) * Artwork::side * 4) return false;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
        return false;
    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream))) return false;
    if (FAILED(stream->InitializeFromFilename(target.c_str(), GENERIC_WRITE))) return false;
    Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))) return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(Artwork::side, Artwork::side))) return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt))) return false;
    // 反预乘或直接写入 32bppBGRA（封面是不透明 JPG/PNG 解码而来，alpha=255，PBGRA 与 BGRA 完全一致）
    if (FAILED(frame->WritePixels(Artwork::side, Artwork::side * 4, static_cast<UINT>(art.pixels.size()),
                                  const_cast<BYTE*>(art.pixels.data()))))
        return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
}
static std::optional<std::array<double, 4>> curveOf(const IJsonValue& value) {
    if (!value || value.ValueType() == JsonValueType::Null) return {};
    auto points = value.GetArray();
    std::array<double, 4> curve{};
    require(points.Size() == curve.size(), L"曲线需要四个控制点坐标");
    for (unsigned index = 0; index < curve.size(); ++index) {
        double point = points.GetNumberAt(index);
        require(point >= 0 && point <= 1, L"曲线坐标须在 0 和 1 之间");
        curve[index] = point;
    }
    return curve;
}

static void validateOrder(const Array& order) {
    constexpr View legacyModules[]{L"music", L"devices", L"verification", L"focus", L"quota"};
    constexpr View fullModules[]{L"music", L"devices", L"verification", L"focus", L"quota", L"clipboard"};
    if (order.Size() == std::size(legacyModules)) {
        for (auto id : legacyModules) {
            bool found = false;
            for (auto item : order)
                if (item.GetString() == id) found = true;
            require(found, L"模块缺失或重复");
        }
        return;
    }
    require(order.Size() == std::size(fullModules), L"模块顺序无效");
    for (auto id : fullModules) {
        bool found = false;
        for (auto item : order)
            if (item.GetString() == id) found = true;
        require(found, L"模块缺失或重复");
    }
}

static Array normalizeOrder(const Array& order) {
    Array out;
    bool hasClipboard = false;
    for (auto item : order) {
        auto id = item.GetString();
        if (id == L"clipboard") hasClipboard = true;
        out.Append(str(id));
    }
    if (!hasClipboard) out.Append(str(L"clipboard"));
    return out;
}

static void validateProgress(View key, View name) {
    constexpr View bars[]{L"Normal", L"Wavy", L"Rounded", L"Thin", L"Thick", L"Gradient", L"Segmented", L"Dots"};
    constexpr View thumbs[]{L"Default",  L"Circle",   L"Square",   L"Pill",   L"Diamond", L"Flower",
                            L"Heart",    L"Cookie",   L"Puffy",    L"Clover", L"Clover8", L"Gem",
                            L"Triangle", L"Pentagon", L"Cookie12", L"Clam"};
    if (key == L"ProgressBarStyle")
        require(std::ranges::find(bars, name) != std::end(bars), L"进度样式无效");
    else
        require(std::ranges::find(thumbs, name) != std::end(thumbs), L"滑块样式无效");
}

static View transportTheme(View name) {
    if (name == L"Ripple") return L"Reef";
    if (name == L"Glaze") return L"Mist";
    constexpr View themes[]{L"Reef", L"Sand", L"Mist", L"InkIsle", L"Tide", L"Whitespace", L"Halo", L"Layered"};
    auto found = std::ranges::find(themes, name);
    require(found != std::end(themes), L"播放控件主题无效");
    return *found;
}

static void validateLayout(const Object& layout) {
    layoutGeometry(layout, 14);
    validateProgress(L"ProgressBarStyle", field(layout, L"barStyle"));
    validateProgress(L"ProgressBarThumb", field(layout, L"thumbStyle"));
    layout.GetNamedBoolean(L"thumbEnabled");
    layout.GetNamedBoolean(L"thumbSpin");
    transportTheme(field(layout, L"transportTheme"));
}

static Array mediaList(View key, const Array& input) {
    Array output;
    bool folders = key == L"LocalFolders";
    size_t limit = folders ? 32767 : key == L"SelectedSources" ? 64 : 256;
    require(input.Size() <= 32, L"最多可配置 32 项");
    for (auto entry : input) {
        auto item = clean(Text(entry.GetString()), limit);
        require(!item.empty() && item.size() <= limit, L"媒体来源或文件夹无效");
        if (folders) {
            Path path(item);
            require(path.is_absolute() && path.root_name().native().size() == 2 && item[1] == L':' &&
                        item.find(L':', 2) == Text::npos,
                    L"请输入本地歌词目录的绝对路径");
        }
        bool seen = false;
        for (auto existing : output)
            if (!_wcsicmp(existing.GetString().c_str(), item.c_str())) {
                seen = true;
                break;
            }
        if (!seen) output.Append(str(item));
    }
    return output;
}

static void migrateMedia(const Object& config) {
    if (config.HasKey(L"AllowedSources")) {
        auto allowed = config.GetNamedArray(L"AllowedSources");
        Array ignored;
        for (auto id :
             {L"Netease", L"QQMusic", L"Kugou", L"Kuwo", L"Spotify", L"Foobar2000", L"MusicBee", L"AIMP", L"Browser"}) {
            bool found = false;
            for (auto player : allowed)
                if (!_wcsicmp(player.GetString().c_str(), id)) {
                    found = true;
                    break;
                }
            if (!found) ignored.Append(str(id));
        }
        config.SetNamedValue(L"IgnoredSources", ignored);
        config.Remove(L"AllowedSources");
        config.SetNamedValue(L"PlayerFilterVersion", num(2));
    }
    for (auto key : {L"SelectedSources", L"IgnoredSources", L"LocalFolders"})
        config.SetNamedValue(key, mediaList(key, config.GetNamedArray(key)));
}

static std::shared_ptr<const MediaPolicy> policyOf(const Object& config) {
    auto policy = std::make_shared<MediaPolicy>();
    policy->browser = config.GetNamedBoolean(L"BrowserMediaEnabled");
    policy->selectedOnly = field(config, L"PlayerResponseMode") == L"Selected";
    policy->onlineLyrics = config.GetNamedBoolean(L"OnlineSongInfo", true);
    policy->neteaseCdpPort = parseNeteaseCdpPort(field(config, L"NeteaseCdpPort", L"9223"));
    for (auto entry : config.GetNamedArray(L"SelectedSources"))
        policy->selected.emplace_back(entry.GetString());
    for (auto entry : config.GetNamedArray(L"IgnoredSources"))
        policy->ignored.emplace_back(entry.GetString());
    for (auto entry : config.GetNamedArray(L"LocalFolders"))
        policy->folders.emplace_back(entry.GetString());
    return policy;
}

static Object defaults() {
    auto result = Object::Parse(LR"({
        "Animation":true,"HoverExpand":false,"AlwaysOnTop":true,"HideWhenPaused":true,
        "ClickAnywhereExpand":true,"CompactTranslation":true,"ChineseTwoLine":true,
        "AutoCompactWidth":true,"CompactWidth":260,"AutoCompactMaxWidth":420,
        "PlayerResponseMode":"All","IgnoredSources":[],"LocalFolders":[],
        "SelectedSources":["Netease","QQMusic","Kugou","Kuwo","SodaMusic","Spotify","AppleMusic","YouTubeMusic","PotPlayer","Foobar2000","MusicBee","AIMP","SaltPlayer","LXMusic","MusicFree","Cider","YesPlayMusic"],
        "Display":"","Floating":false,"SwipeActivities":true,"TopFraction":0.015,
        "dockMode":"Top","dragToSideDock":true,
        "sideDock":{"edge":"Left","yRatio":0.45,"expandTrigger":"Click","coverProgressStyle":"Stroke","englishRotate90":true},
        "taskbar":{"autoAvoidIcons":true,"alignMode":"Auto","positionPct":0,"expandTrigger":"Click","showPlayerBadge":true,"coverProgressStyle":"Stroke","noLyricDisplay":{"searching":"Title","instrumental":"Title","notFound":"Title","customText":"","hideSearchingHint":false}},
        "idleFallback":{"mode":"FallbackChain","pauseGraceSeconds":15,"sessionDebounceMs":1800,"aiFailureTolerance":2,"allowWheelSwitch":true},
        "TaskbarModeEnabled":false,"TaskbarAlwaysShow":true,"TaskbarStyle":"Transparent","TaskbarDockAlign":"Auto","TaskbarPosition":0,"TaskbarWidth":340,
        "HiddenDisplay":"Strip","EdgeHoverRevealEnabled":false,"CapsuleCornerRadius":21,"AutoStart":false,
        "MusicClickOpenApp":false,"TranslationButton":true,"TimerMonoDigits":true,"NotificationClickOpenApp":true,
        "IslandResidentShowSystem":false,"IslandResidentShowDevices":false,
        "ReduceMotionEnabled":false,"AlertAutoDismissEnabled":true,"AlertTimingMultiplier":1.0,"ExpandedTextColor":"#FFFFFF","ExpandedComponentColor":"#A9E6CD",
        "IslandColorSource":"Content","IslandDynamicSeedColor":"#A9E6CD","IslandFontFamily":"",
        "CoverBackground":false,"ExpandedMonetEnabled":true,"LyricColorFromCover":true,"ExpandedCoverOverlay":false,
        "ClassicCapsuleMaterial":"SmokedCrystal","IslandMaterial":"SmokedCrystal","MiniMaterial":"SmokedCrystal","MiniExpandedMaterial":"SmokedCrystal","PopupMaterial":"SmokedCrystal",
        "AcrylicCardFrost":40,"AcrylicCardOpacity":60,"AcrylicCapsuleFrost":40,"AcrylicCapsuleOpacity":0,
        "MusicGlowEnabled":false,"TimerGlowEnabled":false,"UpdateGlowEnabled":false,"MusicGlowMode":"Breath","MusicLyricGlow":true,
        "MailExtensionEnabled":true,"WidgetSystemEnabled":true,"WeatherAlertsEnabled":true,"WeatherCity":"",
        "StartupSignatureEnabled":true,"StartupGreetingEnabled":true,"HiddenEdgeStripEnabled":true,"DynamicColorHighContrast":false,
        "AcrylicAdjustTarget":"Card","NeteaseCdpPort":"9223","GestureTutorialSeen":false,"GesturePracticeSeen":false,
        "AutoCheckUpdatesEnabled":true,"UpdateChannel":"stable","UpdateSource":"gitcode","Language":"auto","WeChatTaskbarWarningAccepted":false,"LocalFoldersConfigured":false,
        "ReminderPlugins":{"hydration":{"enabled":false,"minutes":60,"goalMl":2000,"dailyGoalMl":2000,"servingMl":250},"sedentary":{"enabled":false,"minutes":45}},
        "AiQuotaMonitor":{"enabled":false,"codex":false,"claude":false,"antigravity":false,"cursor":false,"codexQuestions":false,"fiveHour":20,"weekly":10,"relayCurrency":"USD"},
        "AiQuotaSources":[],
        "AiSessionMonitor":{"enabled":true,"watchPath":"","watchDirectoryEnabled":true,"claudeCode":true,"codex":true,"geminiCli":true,"notifyAwaitingApproval":true,"notifyCompleted":true,"notifyFailed":true,"autoHideCompletedSeconds":300},
        "ImAggregator":{"enabled":true,"wechat":true,"qq":true,"dingTalkEnabled":true,"feishuEnabled":true,"discord":true,"telegram":true,"mergeWindowSeconds":8,"privacyMode":false,"uiaBodyCapture":true},
        "DesktopWidgets":[],
        "WeChatMessageHintsEnabled":true,"WeComMessageHintsEnabled":true,"FeishuMessageHintsEnabled":true,"DingTalkMessageHintsEnabled":true,
        "AppEntryRemindersEnabled":false,"AppUsageRemindersEnabled":false,
        "IslandSizeMode":"Classic","IslandModuleOrder":null,"VerificationCodeEnabled":true,
        "TransportTheme":"Layered","MusicExpandedLayout":"Console","ProgressBarStyle":"Normal","ProgressBarThumb":"Pill","ProgressBarThumbEnabled":false,"ProgressBarThumbSpin":false,
        "Translation":true,"WordHighlight":true,"LyricProgressColor":"#DDF6FF","FontSize":14,
        "HideIslandWhenFullscreen":true,"IslandKeepVisibleEnabled":false,"IslandResidentShowTime":true,
        "IslandOpacity":100,"CenterX":0.5,"ProgressBarGlow":true,"BrowserMediaEnabled":true,"OnlineSongInfo":true,"OffsetMilliseconds":0,
        "TodoIslandEnabled":true,"TodoRemindersEnabled":true,"TodoDefaultColor":"#F3D79B",
        "QuickReminderHotkey":"","IslandExpandHotkey":"","IslandToggleVisibleHotkey":"","IslandCycleHotkey":"",
        "ClipboardEnabled":true,"ClipboardHotkey":"Ctrl+Shift+V","ClipboardHistoryLimit":30,
        "ClipboardPaused":false,"ClipboardAutoPaste":false,"ClipboardIgnoreSensitive":true,
        "ClipboardExcludedApps":["KeePass.exe","KeePassXC.exe","1Password.exe","Bitwarden.exe"],
        "FileShelf":{"enabled":true,"autoExpandOnDrag":true,"mode":"copy","maxItems":20,"ttlMinutes":0,"clearOnExit":true,"persist":false,"showPreviewBadge":true},
        "UnreadInbox":{"enabled":true,"maxItems":100,"autoMarkReadOnClick":true,"includeIm":true,"includeSystem":true,"includeMail":true,"includePlugin":true,"collectDuringDnd":true,"mutedSources":[]},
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
    result.SetNamedValue(L"UpdateSource", str(i18n::defaultUpdateSource()));
    if (auto wf = result.GetNamedArray(L"WorkflowModules", Array{}); wf.Size() > 0) {
        for (unsigned i = 0; i < wf.Size(); ++i) {
            auto item = wf.GetObjectAt(i);
            auto id = field(item, L"id");
            auto name = field(item, L"name");
            item.SetNamedValue(L"name", str(i18n::resolveBuiltinWorkflowName(id, name)));
        }
    }
    result.SetNamedValue(L"MusicCustomLayout", defaultLayout());
    Sounds::defaults(result);
    return result;
}

static void localizeBuiltinWorkflows(const Object& cfg) {
    if (!cfg.HasKey(L"WorkflowModules")) return;
    try {
        auto wf = cfg.GetNamedArray(L"WorkflowModules");
        for (unsigned i = 0; i < wf.Size(); ++i) {
            auto item = wf.GetObjectAt(i);
            auto id = field(item, L"id");
            auto name = field(item, L"name");
            auto resolved = i18n::resolveBuiltinWorkflowName(id, name);
            if (resolved != name) item.SetNamedValue(L"name", str(resolved));
        }
    } catch (...) {}
}

static Object safeSpringObject(const Object& motion, bool replaceInvalid) {
    if (auto springVal = motion.TryLookup(L"Spring"); springVal && springVal.ValueType() == JsonValueType::Object) {
        return springVal.GetObject();
    }
    Object fallback;
    if (replaceInvalid) {
        motion.SetNamedValue(L"Spring", fallback);
    }
    return fallback;
}

static Object serializeFileShelfConfig(const shelf::ShelfConfig& cfg) {
    Object scfg;
    scfg.SetNamedValue(L"enabled", flag(cfg.enabled));
    scfg.SetNamedValue(L"autoExpandOnDrag", flag(cfg.autoExpandOnDrag));
    scfg.SetNamedValue(L"mode", str(shelf::modeToString(cfg.mode)));
    scfg.SetNamedValue(L"maxItems", num(static_cast<double>(cfg.maxItems)));
    scfg.SetNamedValue(L"ttlMinutes", num(static_cast<double>(cfg.ttlMinutes)));
    scfg.SetNamedValue(L"clearOnExit", flag(cfg.clearOnExit));
    scfg.SetNamedValue(L"persist", flag(cfg.persistOnExit));
    scfg.SetNamedValue(L"showPreviewBadge", flag(cfg.showPreviewBadge));
    return scfg;
}

static void migrateLegacyFileShelfAliases(const Object& stored) {
    auto shelfVal = stored.TryLookup(L"FileShelf");
    if (!shelfVal || shelfVal.ValueType() != JsonValueType::Object) return;
    auto shelfObj = shelfVal.GetObject();
    if (!shelfObj.HasKey(L"mode")) {
        if (auto legacyMode = shelfObj.TryLookup(L"transferMode");
            legacyMode && legacyMode.ValueType() == JsonValueType::String) {
            shelfObj.SetNamedValue(L"mode", legacyMode);
        }
    }
    if (!shelfObj.HasKey(L"ttlMinutes")) {
        if (auto legacyTtl = shelfObj.TryLookup(L"autoExpireMinutes");
            legacyTtl && legacyTtl.ValueType() == JsonValueType::Number) {
            shelfObj.SetNamedValue(L"ttlMinutes", legacyTtl);
        }
    }
}

static void deepMergeSettingsObject(const Object& target, const Object& source, bool isRoot = false) {
    for (auto pair : source) {
        const auto key = pair.Key();
        const auto val = pair.Value();
        if (isRoot) {
            if (val.ValueType() == JsonValueType::Null && View(key).ends_with(L"SoundSource")) continue;
            if (key == L"IslandModuleOrder") {
                try {
                    if (val.ValueType() != JsonValueType::Null) {
                        validateOrder(val.GetArray());
                        target.SetNamedValue(key, normalizeOrder(val.GetArray()));
                        continue;
                    }
                } catch (...) {
                    continue;
                }
            } else if (key == L"CapsuleCornerRadius" && val.ValueType() == JsonValueType::Null) {
                continue;
            }
        }
        if (target.HasKey(key)) {
            auto existing = target.Lookup(key);
            if (existing.ValueType() == JsonValueType::Object && val.ValueType() == JsonValueType::Object) {
                deepMergeSettingsObject(existing.GetObject(), val.GetObject(), false);
                continue;
            }
            if (existing.ValueType() != val.ValueType()) {
                // 逐字段容错：类型不匹配时回退默认值，不锁死合法 JSON 文件
                continue;
            }
        }
        target.SetNamedValue(key, val);
    }
}

static bool migrateLegacyMaterialField(const Object& obj, View key) {
    auto val = obj.TryLookup(key);
    if (!val || val.ValueType() != JsonValueType::String) return false;
    const auto current = Text(val.GetString());
    if (current == L"m3eLight") {
        obj.SetNamedValue(key, str(L"couiLight"));
        return true;
    }
    if (current == L"m3eDark") {
        obj.SetNamedValue(key, str(L"couiDark"));
        return true;
    }
    return false;
}

static bool migrateLegacyWidgetMaterials(const Object& cfg) {
    bool migrated = false;
    migrated = migrateLegacyMaterialField(cfg, L"DesktopWidgetMaterial") || migrated;
    migrated = migrateLegacyMaterialField(cfg, L"WidgetMaterial") || migrated;
    for (auto listKey : {L"DesktopWidgets", L"OverviewWidgets"}) {
        auto arrVal = cfg.TryLookup(listKey);
        if (!arrVal || arrVal.ValueType() != JsonValueType::Array) continue;
        auto arr = arrVal.GetArray();
        for (unsigned i = 0; i < arr.Size(); ++i) {
            if (arr.GetAt(i).ValueType() != JsonValueType::Object) continue;
            auto item = arr.GetObjectAt(i);
            migrated = migrateLegacyMaterialField(item, L"material") || migrated;
            migrated = migrateLegacyMaterialField(item, L"Material") || migrated;
        }
    }
    return migrated;
}

static void loadAndNormalizeSettings(const Object& stored, Object& target, bool& needsPersist) {
    migrateLegacyFileShelfAliases(stored);
    deepMergeSettingsObject(target, stored, true);
    try {
        Sounds::migrate(target, stored);
    } catch (...) {}
    try {
        migrateMedia(target);
    } catch (...) {}
    const bool legacyMaterialsMigrated = migrateLegacyWidgetMaterials(target);
    auto motion = target.GetNamedObject(L"Motion", defaults().GetNamedObject(L"Motion"));
    try {
        target.SetNamedValue(L"TransportTheme", str(transportTheme(field(target, L"TransportTheme"))));
    } catch (...) {
        target.SetNamedValue(L"TransportTheme", str(L"Layered"));
    }
    if (auto style = field(target, L"TaskbarStyle"); style != L"Transparent" && style != L"Pill")
        target.SetNamedValue(L"TaskbarStyle", str(L"Transparent"));
    if (auto align = field(target, L"TaskbarDockAlign");
        align != L"Free" && align != L"Auto" && align != L"Left" && align != L"Right")
        target.SetNamedValue(L"TaskbarDockAlign", str(L"Auto"));
    if (auto hidden = field(target, L"HiddenDisplay"); hidden != L"None" && hidden != L"Strip" && hidden != L"Mini")
        target.SetNamedValue(L"HiddenDisplay", str(L"Strip"));
    target.SetNamedValue(L"TaskbarPosition", num(std::clamp(target.GetNamedNumber(L"TaskbarPosition", 0.), 0., 100.)));
    target.SetNamedValue(L"TaskbarWidth", num(std::clamp(target.GetNamedNumber(L"TaskbarWidth", 340.), 220., 640.)));
    double capRadius = target.GetNamedNumber(L"CapsuleCornerRadius", 21.);
    target.SetNamedValue(L"CapsuleCornerRadius", num(capRadius <= 0 ? 21. : std::clamp(capRadius, 8., 32.)));
    target.SetNamedValue(L"AlertTimingMultiplier",
                         num(a11y::clampTimingMultiplier(target.GetNamedNumber(L"AlertTimingMultiplier", 1.0))));
    try {
        validateLayout(target.GetNamedObject(L"MusicCustomLayout"));
    } catch (...) {
        target.SetNamedValue(L"MusicCustomLayout", defaultLayout());
    }
    try {
        curveOf(motion.TryLookup(L"Curve"));
    } catch (...) {
        motion.SetNamedValue(L"Curve", nil());
    }
    auto spring = safeSpringObject(motion, true);
    for (auto key : {L"Radius", L"Duration", L"CollapseDuration"})
        if (motion.HasKey(key)) {
            try {
                motion.GetNamedNumber(key);
            } catch (...) {
                motion.Remove(key);
            }
        }
    for (auto key : {L"Stiffness", L"Damping", L"Mass"})
        if (spring.HasKey(key)) {
            try {
                spring.GetNamedNumber(key);
            } catch (...) {
                spring.Remove(key);
            }
        }
    bool quotaCfgMigrated = false;
    bool quotaProfilesMigrated = false;
    auto protectedQuotaCfg =
        AiQuotaMonitor::protectConfigSecrets(target.GetNamedObject(L"AiQuotaMonitor", Object{}), &quotaCfgMigrated);
    auto protectedQuotaSources = AiQuotaMonitor::protectProfilesSecrets(
        target.GetNamedArray(L"AiQuotaSources", Array{}), &quotaProfilesMigrated);
    if (quotaCfgMigrated || quotaProfilesMigrated) {
        target.SetNamedValue(L"AiQuotaMonitor", protectedQuotaCfg);
        target.SetNamedValue(L"AiQuotaSources", protectedQuotaSources);
    }
    needsPersist = legacyMaterialsMigrated || quotaCfgMigrated || quotaProfilesMigrated;
}

Model::Model(Settings& settings, HWND host) : server(settings), window(host), config(defaults()) {
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    const auto baseDir = Path(exe).parent_path();
    i18n::init(baseDir, "auto");
    const auto launchPlan = dotisle::launch::resolveControlCenterExecutable(baseDir);
    center = launchPlan.executable;
    if (server.media ||
        (server.name.starts_with(L"LyricIsland.Settings.test.cpp.") && !environment(L"DOTISLE_TEST_STORE").empty()))
        directory = server.data;
    if (!directory.empty()) {
        try {
            auto file = directory / L"settings.json";
            if (std::filesystem::exists(file)) {
                auto stored = Object::Parse(readJson(file));
                bool needsPersist = false;
                loadAndNormalizeSettings(stored, config, needsPersist);
                if (needsPersist) {
                    try {
                        saveJson(file, config);
                    } catch (...) {}
                }
            }
        } catch (...) {
            invalidSettings = true;
            config = defaults();
            error = L"settings.json 读取失败，原文件已保留";
        }
    }
    i18n::setLanguage(i18n::wideToUtf8(field(config, L"Language", L"auto")));
    localizeBuiltinWorkflows(config);
    server.mediaPolicy.store(policyOf(config));
    struct HotkeySpec {
        HotkeySlot slot;
        const wchar_t* settingKey;
        const wchar_t* snapshotValueKey;
        const wchar_t* snapshotActiveKey;
        const char* labelKey;
        const wchar_t* fallbackLabel;
    };
    static constexpr HotkeySpec kHotkeySpecs[] = {
        {HotkeySlot::quickReminder, L"QuickReminderHotkey", L"quickHotkey", L"quickHotkeyActive",
         "island.model.hotkey.quickReminder", L"快速提醒快捷键"},
        {HotkeySlot::islandExpand, L"IslandExpandHotkey", L"islandExpandHotkey", L"islandExpandHotkeyActive",
         "island.model.hotkey.islandExpand", L"展开/收起灵动岛快捷键"},
        {HotkeySlot::islandToggleVisible, L"IslandToggleVisibleHotkey", L"islandToggleVisibleHotkey",
         L"islandToggleVisibleHotkeyActive", "island.model.hotkey.islandToggleVisible", L"显示/隐藏灵动岛快捷键"},
        {HotkeySlot::islandCycle, L"IslandCycleHotkey", L"islandCycleHotkey", L"islandCycleHotkeyActive",
         "island.model.hotkey.islandCycle", L"切换岛面活动快捷键"},
    };
    if (server.media && !testPipe()) {
        for (const auto& spec : kHotkeySpecs) {
            try {
                binding.change(spec.slot, Shortcut::parse(field(config, spec.settingKey)));
            } catch (const wchar_t* message) {
                error = i18n::tr(spec.labelKey, spec.fallbackLabel) + L"：" + message;
            }
        }
        try {
            binding.change(HotkeySlot::clipboard, Shortcut::parse(field(config, L"ClipboardHotkey", L"Ctrl+Shift+V")));
            clipboardHotkeyError.clear();
        } catch (const wchar_t* message) {
            clipboardHotkeyError = message;
        }
    }
    applyClipboardPolicy();
    if (!directory.empty()) {
        try {
            auto pinFile = directory / L"clipboard-pins.json";
            if (std::filesystem::exists(pinFile)) {
                clipboard.loadPinnedJson(winrt::to_string(readJson(pinFile)));
                clipboard.loadPinnedImageBlobs(directory / L"clipboard-blobs");
            }
        } catch (...) {}
    }
    extensions.load(directory);
    loadMultiMonitorAndPluginConfig();
    focus.load(directory);
    tasks.load(directory);
    stats.load(directory, tasks.today);
    automation.load(directory, tasks.today);
    if (!stats.error.empty()) error = stats.error;
    notifications.load(directory,
                       static_cast<unsigned>(std::clamp(config.GetNamedNumber(L"NotificationHistoryDays"), 1., 30.)));
    nextPrune = GetTickCount64() + 3600000;
    refreshDisplays();
#if defined(DOTISLE_ENABLE_TEST_HOOKS) && DOTISLE_ENABLE_TEST_HOOKS
    updater.configure(
        directory,
        [settings = &server]() {
            settings->send(L"refresh");
            SetEvent(settings->wake.get());
        },
        testPipe() ? environment(L"DOTISLE_TEST_UPDATE_ENDPOINT") : Text{},
        testPipe() ? environment(L"DOTISLE_TEST_UPDATE_PUBKEY") : Text{});
#else
    updater.configure(directory, [settings = &server]() {
        settings->send(L"refresh");
        SetEvent(settings->wake.get());
    });
#endif
    refreshWidgetSources();
    loadShelf();
    aiSessions.setWindowFocusAdapter(ai_session::createWin32WindowFocusAdapter());
    loadAiSessionConfig();
    imAggregator.setWindowFocusAdapter(ai_session::createWin32WindowFocusAdapter());
    loadImAggregatorConfig();
    loadUnreadInboxConfig();
    unreadInbox.syncFromImAggregator(imAggregator);
    loadCalendarSyncConfig();
    if (server.media && !testPipe()) {
        imUiaCapturer.start(imAggregator.config());
    }
    hydrationDate = field(config, L"WaterDate");
    hydrationDrankMl = static_cast<int>(config.GetNamedNumber(L"WaterMl", 0));
    cachedCapabilities = Object::Parse(kDefaultCapabilitiesJson);
    lastTasksRev = tasks.revision();
    lastRulesRev = automation.revision();
    lastFocusRev = focus.revision();
    lastNotifRev = notifications.revision();
    const auto startupTick = GetTickCount64();
    resolveCenterFrontend(startupTick, true);
    resolveSettingsDark(startupTick, true);
    telemetry.start(window, server.stop.get(), server.telemetryReady.get(), buildTelemetryConfig());
    aiSessionWorker.start(
        aiSessions.config(), aiSessionScanPaths(),
        [ev = server.aiSessionReady.get()]() {
            if (ev) SetEvent(ev);
        },
        1500u);
    publish();
    refreshStateRevision();
    // 首次启动直接展示灵动岛，控制中心以 warm 模式驻留后台，不再强行弹出新手教程拦截用户
    if ((server.media && !testPipe()) || (testPipe() && !environment(L"DOTISLE_TEST_WIDGETS").empty())) {
        try {
            startCenter(true);
        } catch (...) {
            error = L"无法启动本地 API 和控制中心";
        }
    }
}

Model::~Model() {
    if (calendarSyncWorker.joinable()) {
        calendarSyncWorker.request_stop();
        if (calendarFetchAdapter) calendarFetchAdapter->cancelActiveRequests();
        calendarSyncWorker.join();
    }
    if (shelfTransferWorker.joinable()) shelfTransferWorker.join();
    NeteaseWindow::shutdownAttentionGuard();
    imUiaCapturer.stop();
    aiSessionWorker.stop();
    telemetry.stop();
}

void Model::persistSettings(const Object& value) const {
    if (!directory.empty() && !invalidSettings) saveJson(directory / L"settings.json", value);
}

TelemetryConfig Model::buildTelemetryConfig() const {
    TelemetryConfig cfg;
    const bool production = server.media && !testPipe();
    const bool allow = allowAlerts();
    const bool hasVisibleSecondary =
        enabled && !server.manual && hasVisibleSecondaryIsland(&multiMonitor.currentPlan());
    bool hasVisibleDesktopWidget = desktopGpu || desktopDisk || desktopNet || desktopAudio;
    if (!hasVisibleDesktopWidget && config.GetNamedBoolean(L"WidgetSystemEnabled", true)) {
        for (auto entry : config.GetNamedArray(L"DesktopWidgets", Array{})) {
            if (entry.ValueType() == JsonValueType::Object && !entry.GetObject().GetNamedBoolean(L"hidden", false)) {
                hasVisibleDesktopWidget = true;
                break;
            }
        }
    }
    const bool surfaceVisible =
        isTelemetrySurfaceVisible(server.locked, server.fullscreen, hasVisibleSecondary, hasVisibleDesktopWidget);
    const bool islandVisible = enabled && !server.manual && surfaceVisible;
    bool wantGpu = false, wantNet = false, wantDisk = false, wantMic = false;
    bool wantMetrics =
        config.GetNamedBoolean(L"IslandResidentShowSystem") || config.GetNamedBoolean(L"IslandKeepVisibleEnabled");
    if (islandVisible && config.HasKey(L"persistent") &&
        config.Lookup(L"persistent").ValueType() == JsonValueType::Object) {
        auto po = config.GetNamedObject(L"persistent");
        if (field(po, L"mode", L"active_only") != L"active_only") {
            wantMetrics = true;
            if (po.HasKey(L"widgets") && po.Lookup(L"widgets").ValueType() == JsonValueType::Array) {
                auto warr = po.GetNamedArray(L"widgets");
                for (uint32_t i = 0; i < warr.Size(); ++i) {
                    if (warr.GetAt(i).ValueType() != JsonValueType::Object) continue;
                    auto wi = warr.GetObjectAt(i);
                    if (!wi.GetNamedBoolean(L"enabled", false)) continue;
                    auto wid = field(wi, L"id");
                    if (wid == L"gpu")
                        wantGpu = true;
                    else if (wid == L"network")
                        wantNet = true;
                    else if (wid == L"disk")
                        wantDisk = true;
                    else if (wid == L"mic")
                        wantMic = true;
                }
            }
        }
    }
    auto dm = field(config, L"dockMode", config.GetNamedBoolean(L"TaskbarModeEnabled") ? L"Taskbar" : L"Top");
    const bool taskbarOrSide = production && surfaceVisible && (dm == L"Taskbar" || dm == L"Side");
    const bool residentDevices =
        config.GetNamedBoolean(L"IslandResidentShowDevices") || config.GetNamedBoolean(L"DeviceRemindersEnabled");

    cfg.production = production;
    cfg.sampleMetrics = (islandVisible && wantMetrics) || (surfaceVisible && (desktopGpu || desktopNet || desktopDisk));
    cfg.collectGpu = wantGpu || (surfaceVisible && desktopGpu);
    cfg.collectNet = wantNet || (surfaceVisible && desktopNet);
    cfg.collectDisk = wantDisk || (surfaceVisible && desktopDisk);
    cfg.collectMic = wantMic;
    cfg.collectAudio = surfaceVisible && desktopAudio;
    cfg.taskbarOrSide = taskbarOrSide;
    cfg.sampleBatteries = production && surfaceVisible && (residentDevices || taskbarOrSide);
    cfg.batteryIntervalMs = taskbarOrSide ? 10000ULL : 30000ULL;
    cfg.pollSystemState = production && enabled && !server.manual && server.osdEnabled && surfaceVisible;
    cfg.devices = DeviceConfig::fromSettings(config, allow && production);
    cfg.plugins = extensions.enabledTargets();
    return cfg;
}

void Model::advancePractice(View step) {
    if (!practice.active || practice.index >= practice.steps.size()) return;
    if (practice.steps[practice.index] != step) return;
    ++practice.index;
    practice.until = GetTickCount64() + 180000;
    publish(false);
    SetEvent(server.wake.get());
}

void Model::stopPractice() {
    if (!practice.active) return;
    practice.active = false;
    enabled = practice.prevEnabled;
    server.tier = practice.prevTier;
    selected = practice.prevSelected;
    practice.owner.clear();
    practice.steps.clear();
    practice.index = 0;
    publish(false);
    SetEvent(server.wake.get());
}

void Model::refreshDisplays() {
    monitors.Clear();
    std::vector<multi_monitor::MonitorDescriptor> descriptors;
    POINT cursor{};
    HMONITOR cursorMon = GetCursorPos(&cursor) ? MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST) : nullptr;
    const HMONITOR fullscreenMon = server.fullscreenMonitor.load();
    for (auto& screen : displays()) {
        Object item;
        item.SetNamedValue(L"device", str(screen.device));
        item.SetNamedValue(L"id", str(screen.id));
        item.SetNamedValue(L"label", str(screen.label));
        item.SetNamedValue(L"dpi", num(screen.dpi));
        item.SetNamedValue(L"primary", flag(screen.primary));
        monitors.Append(item);

        multi_monitor::MonitorDescriptor desc{};
        desc.monitorId = wideToUtf8(screen.id);
        desc.deviceName = wideToUtf8(screen.device);
        desc.friendlyName = wideToUtf8(screen.label);
        desc.primary = screen.primary;
        desc.bounds = {screen.area.left, screen.area.top, screen.area.right, screen.area.bottom};
        desc.workArea = desc.bounds;
        desc.dpi = screen.dpi;
        desc.focused = (cursorMon != nullptr && screen.handle == cursorMon);
        desc.fullscreenActive = (fullscreenMon != nullptr && screen.handle == fullscreenMon);
        descriptors.push_back(std::move(desc));
    }
    multiMonitor.updateTopology(std::move(descriptors));
    publishMultiMonitorPlan();
    markStateChanged();
    SetEvent(server.wake.get());
}

void Model::rememberPosition() {
    require(!invalidSettings && config.GetNamedBoolean(L"Floating"), L"悬浮位置不可保存");
    RECT rect{};
    if (!GetWindowRect(window, &rect)) return;
    auto monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    for (const auto& screen : displays())
        if (screen.handle == monitor) {
            auto area = screen.area;
            double scale = screen.dpi / 96.;
            double horizontal = ((rect.left + rect.right) * 0.5 - area.left) / (area.right - area.left);
            double upper = (rect.top - area.top + 24 * scale) / std::max(1., area.bottom - area.top - 40 * scale);
            auto next = Object::Parse(config.Stringify());
            next.SetNamedValue(L"Display", str(screen.id));
            next.SetNamedValue(L"CenterX", num(std::clamp(horizontal, 0.05, 0.95)));
            next.SetNamedValue(L"TopFraction", num(std::clamp(upper, 0., 0.95)));
            if (!directory.empty()) saveJson(directory / L"settings.json", next);
            config = next;
            markSettingsChanged();
            publish();
            refreshStateRevision();
            return;
        }
}

bool Model::configure(View command, const Object& value) {
    require(!invalidSettings, L"设置文件异常，原文件已保留");
    markSettingsChanged();
    auto base = defaults();
    auto next = Object::Parse(config.Stringify());
    if (command == L"update") {
        struct HotkeyEntry {
            HotkeySlot slot;
            const wchar_t* key;
        };
        static constexpr HotkeyEntry kHotkeys[] = {
            {HotkeySlot::quickReminder, L"QuickReminderHotkey"},
            {HotkeySlot::islandExpand, L"IslandExpandHotkey"},
            {HotkeySlot::islandToggleVisible, L"IslandToggleVisibleHotkey"},
            {HotkeySlot::islandCycle, L"IslandCycleHotkey"},
            {HotkeySlot::clipboard, L"ClipboardHotkey"},
        };
        auto updateKey = field(value, L"key");
        const HotkeyEntry* matched = nullptr;
        for (const auto& entry : kHotkeys) {
            if (updateKey == entry.key) {
                matched = &entry;
                break;
            }
        }
        if (matched) {
            auto shortcut = Shortcut::parse(value.GetNamedString(L"value"));
            auto matchesExisting = [](View existing, View label) -> bool {
                if (existing.empty()) return false;
                try {
                    return Shortcut::parse(existing).label == label;
                } catch (...) {
                    return false;
                }
            };
            if (!shortcut.label.empty()) {
                for (const auto& other : kHotkeys) {
                    if (other.slot != matched->slot) {
                        if (matchesExisting(field(config, other.key), shortcut.label)) {
                            if (matched->slot == HotkeySlot::clipboard)
                                clipboardHotkeyError = L"该快捷键已被其他功能占用，请更换组合";
                            throw L"该快捷键已被其他功能占用，请更换组合";
                        }
                    }
                }
            }
            next.SetNamedValue(matched->key, str(shortcut.label));
            bool bound = binding.active(matched->slot);
            if (server.media && !testPipe()) {
                try {
                    binding.change(matched->slot, std::move(shortcut));
                    if (matched->slot == HotkeySlot::clipboard) clipboardHotkeyError.clear();
                } catch (const wchar_t* message) {
                    if (matched->slot == HotkeySlot::clipboard) clipboardHotkeyError = message;
                    throw;
                }
            } else if (matched->slot == HotkeySlot::clipboard) {
                clipboardHotkeyError.clear();
            }
            try {
                if (!directory.empty()) saveJson(directory / L"settings.json", next);
            } catch (...) {
                if (server.media && !testPipe()) {
                    try {
                        binding.change(matched->slot,
                                       bound ? Shortcut::parse(field(config, matched->key)) : Shortcut{});
                    } catch (...) {}
                }
                throw;
            }
            config = next;
            return matched->slot == HotkeySlot::clipboard;
        }
    }
    if (Sounds::change(next, command, value)) {
        if (!directory.empty()) saveJson(directory / L"settings.json", next);
        sounds.poll(false);
        config = next;
        return false;
    }
    if (command == L"resetAppearance") {
        next.SetNamedValue(L"Floating", flag(false));
        next.SetNamedValue(L"FontSize", num(14));
        next.SetNamedValue(L"CompactWidth", num(260));
    } else if (command == L"resetSettingsColors") {
        for (auto key : {L"SettingsLightAccentColor", L"SettingsDarkAccentColor", L"ControlCenterCustomColor"})
            next.SetNamedValue(key, base.Lookup(key));
    } else if (command == L"resetMotion") {
        next.SetNamedValue(L"Motion", base.Lookup(L"Motion"));
    } else if (command == L"toggleNotifications") {
        if (!config.GetNamedBoolean(L"NotificationsEnabled"))
            next.SetNamedValue(L"NotificationsEnabled", flag(true));
        else
            next.SetNamedValue(L"PauseNotifications", flag(!config.GetNamedBoolean(L"PauseNotifications")));
    } else if (command == L"toggleAutoStart") {
        bool target = !config.GetNamedBoolean(L"AutoStart", false);
        if (!testPipe()) {
            wchar_t exe[32768]{};
            GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
            require(writeAutoStart(target, exe), L"开机自启写入失败");
        }
        next.SetNamedValue(L"AutoStart", flag(target));
    } else {
        auto key = field(value, L"key");
        auto data = value.Lookup(L"value");
        bool motion = key.starts_with(L"Motion") || key.starts_with(L"Spring");
        bool capNull = key == L"CapsuleCornerRadius" && data.ValueType() == JsonValueType::Null;
        require(
            motion || capNull || key == L"IslandModuleOrder" ||
                (key != L"SoundLibraryVersion" && base.HasKey(key) && base.Lookup(key).ValueType() == data.ValueType()),
            L"不支持的设置或类型错误");
        if (key == L"IslandModuleOrder") {
            validateOrder(data.GetArray());
            data = normalizeOrder(data.GetArray());
        } else if (key == L"ClipboardHistoryLimit") {
            integer(value, L"value", 30, 10, 200);
        } else if (key == L"ClipboardExcludedApps") {
            auto apps = data.GetArray();
            require(apps.Size() <= 64, L"排除应用列表过长");
            Array cleaned;
            for (unsigned index = 0; index < apps.Size(); ++index) {
                auto app = clean(Text(apps.GetStringAt(index)), 260);
                if (!app.empty()) cleaned.Append(str(app));
            }
            data = cleaned;
        } else if (key == L"PlayerResponseMode")
            require(data.GetString() == L"All" || data.GetString() == L"Selected", L"播放器响应范围无效");
        else if (key == L"SelectedSources" || key == L"IgnoredSources" || key == L"LocalFolders") {
            data = mediaList(key, data.GetArray());
            if (key == L"LocalFolders") next.SetNamedValue(L"LocalFoldersConfigured", flag(true));
        } else if (key == L"Display")
            data = str(clean(Text(data.GetString()), 256));
        else if (key == L"TransportTheme")
            data = str(transportTheme(data.GetString()));
        else if (key == L"MusicExpandedLayout") {
            auto ml = data.GetString();
            require(ml == L"Console" || ml == L"SideBySide" || ml == L"Separated" || ml == L"LyricFocus" ||
                        ml == L"LyricRight" || ml == L"Immersive",
                    L"音乐展开布局无效");
        } else if (key == L"ClassicCapsuleMaterial" || key == L"IslandMaterial" || key == L"MiniMaterial" ||
                   key == L"MiniExpandedMaterial" || key == L"PopupMaterial") {
            auto mat = data.GetString();
            require(mat == L"SmokedCrystal" || mat == L"LightField" || mat == L"AcrylicClassic" || mat == L"Acrylic" ||
                        mat == L"LiquidGlass" || mat == L"Glass",
                    L"材质选项无效");
        } else if (key == L"IslandColorSource") {
            auto src = data.GetString();
            require(src == L"Content" || src == L"System" || src == L"Custom", L"颜色来源无效");
        } else if (key == L"MusicGlowMode") {
            auto gm = data.GetString();
            require(gm == L"Breath" || gm == L"Rhythm", L"光晕模式无效");
        } else if (key == L"AcrylicCardFrost" || key == L"AcrylicCardOpacity" || key == L"AcrylicCapsuleFrost" ||
                   key == L"AcrylicCapsuleOpacity") {
            require(data.GetNumber() >= 0 && data.GetNumber() <= 100, L"亚克力参数须在 0 和 100 之间");
        } else if (key == L"IslandFontFamily") {
            data = str(clean(Text(data.GetString()), 128));
        } else if (key == L"MusicCustomLayout")
            validateLayout(data.GetObject());
        else if (key == L"IslandSizeMode") {
            // 已移除迷你胶囊，统一收敛为标准灵动岛 Classic（兼容旧配置文件）
            data = str(L"Classic");
        } else if (key == L"HiddenDisplay") {
            auto hd = data.GetString();
            if (hd == L"Mini")
                data = str(L"Strip");
            else
                require(hd == L"None" || hd == L"Strip", L"隐藏样式无效");
        } else if (key == L"CapsuleCornerRadius") {
            if (data.ValueType() == JsonValueType::Null)
                data = num(21.);
            else
                require(data.GetNumber() >= 8 && data.GetNumber() <= 32, L"胶囊圆角须在 8 和 32 之间");
        } else if (key == L"AutoStart") {
            if (!testPipe()) {
                wchar_t exe[32768]{};
                GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
                require(writeAutoStart(data.GetBoolean(), exe), L"开机自启写入失败");
            }
        } else if (key == L"dockMode") {
            auto dm = data.GetString();
            require(dm == L"Top" || dm == L"Side" || dm == L"Taskbar", L"停靠模式无效");
            next.SetNamedValue(L"TaskbarModeEnabled", flag(dm == L"Taskbar"));
            if (dm == L"Side") {
                next.SetNamedValue(L"dragToSideDock", flag(true));
                next.SetNamedValue(L"Floating", flag(false));
            }
        } else if (key == L"dragToSideDock") {
            bool on = data.GetBoolean();
            if (on) {
                // 沿屏边拖拽吸附与自由浮动严格互斥
                next.SetNamedValue(L"Floating", flag(false));
            } else if (field(next, L"dockMode", L"Top") == L"Side") {
                next.SetNamedValue(L"dockMode", str(L"Top"));
            }
        } else if (key == L"Floating") {
            bool on = data.GetBoolean();
            if (on) {
                // 开启自由浮动时自动关闭沿屏边拖拽吸附，并回归顶部灵动岛
                next.SetNamedValue(L"dragToSideDock", flag(false));
                if (field(next, L"dockMode", L"Top") == L"Side") {
                    next.SetNamedValue(L"dockMode", str(L"Top"));
                }
            }
        } else if (key == L"TaskbarModeEnabled") {
            bool on = data.GetBoolean();
            next.SetNamedValue(
                L"dockMode",
                str(on ? L"Taskbar"
                       : (field(next, L"dockMode", L"Top") == L"Taskbar" ? L"Top" : field(next, L"dockMode", L"Top"))));
        } else if (key == L"sideDock" || key == L"taskbar" || key == L"idleFallback") {
            // 合并局部对象字段，保留未传出的缺省子字段
            auto existing = next.GetNamedObject(key, Object{});
            auto incoming = data.GetObject();
            for (const auto& kv : incoming) {
                existing.SetNamedValue(kv.Key(), kv.Value());
            }
            if (key == L"taskbar") {
                if (existing.HasKey(L"alignMode"))
                    next.SetNamedValue(L"TaskbarDockAlign", existing.Lookup(L"alignMode"));
                if (existing.HasKey(L"positionPct"))
                    next.SetNamedValue(L"TaskbarPosition", existing.Lookup(L"positionPct"));
            }
            data = existing;
        } else if (key == L"TaskbarStyle")
            require(data.GetString() == L"Transparent" || data.GetString() == L"Pill", L"任务栏外观无效");
        else if (key == L"TaskbarDockAlign") {
            require(data.GetString() == L"Free" || data.GetString() == L"Auto" || data.GetString() == L"Left" ||
                        data.GetString() == L"Right",
                    L"任务栏停靠方式无效");
            auto tb = next.GetNamedObject(L"taskbar", Object{});
            tb.SetNamedValue(L"alignMode", data);
            next.SetNamedValue(L"taskbar", tb);
        } else if (key == L"TaskbarPosition") {
            require(data.GetNumber() >= 0 && data.GetNumber() <= 100, L"任务栏位置须在 0 和 100 之间");
            next.SetNamedValue(L"TaskbarDockAlign", str(L"Free"));
            auto tb = next.GetNamedObject(L"taskbar", Object{});
            tb.SetNamedValue(L"positionPct", data);
            tb.SetNamedValue(L"alignMode", str(L"Free"));
            next.SetNamedValue(L"taskbar", tb);
        } else if (key == L"TaskbarWidth")
            require(data.GetNumber() >= 220 && data.GetNumber() <= 640, L"任务栏宽度须在 220 和 640 之间");
        else if (key == L"SystemStateHintPlacement")
            require(data.GetString() == L"Island" || data.GetString() == L"Bottom", L"系统状态提示位置无效");
        else if (key == L"ProgressBarThumb" || key == L"ProgressBarStyle")
            validateProgress(key, data.GetString());
        else if (key == L"MotionCurve") {
            curveOf(data);
            next.GetNamedObject(L"Motion").SetNamedValue(L"Curve", data);
        } else if (motion) {
            const struct {
                View name;
                double low, high;
            } ranges[]{
                {L"MotionRadius", 8, 48},        {L"MotionDuration", 250, 1200}, {L"MotionCollapseDuration", 150, 700},
                {L"SpringStiffness", 100, 1000}, {L"SpringMass", 0.3, 2},        {L"SpringDamping", 10, 80}};
            auto match = std::ranges::find_if(ranges, [&](auto& item) { return item.name == key; });
            require(match != std::end(ranges) && data.GetNumber() >= match->low && data.GetNumber() <= match->high,
                    L"动画参数无效");
            auto options = next.GetNamedObject(L"Motion");
            if (key.starts_with(L"Spring")) {
                auto spring = options.GetNamedObject(L"Spring", Object{});
                spring.SetNamedValue(key.substr(6), data);
                options.SetNamedValue(L"Spring", spring);
            } else
                options.SetNamedValue(key.substr(6), data);
        } else if (key == L"NotificationAllowedApps" || key == L"NotificationBlockedApps") {
            auto apps = data.GetArray();
            require(apps.Size() <= 256, L"应用列表过长");
            for (unsigned index = 0; index < apps.Size(); ++index) {
                auto id = clean(Text(apps.GetStringAt(index)), 300);
                require(!id.empty(), L"应用标识不能为空");
                apps.SetAt(index, str(id));
            }
        } else if (key == L"NotificationHistoryDays") {
            integer(value, L"value", 7, 1, 30);
        } else if (key == L"SettingsTheme") {
            auto theme = field(value, L"value");
            require(theme == L"Light" || theme == L"Dark" || theme == L"System", L"主题无效");
        } else if (key == L"Language") {
            auto lang = field(value, L"value");
            require(lang == L"auto" || lang == L"zh-CN" || lang == L"en-US", L"语言设置无效");
        } else if (key == L"WorkflowModules") {
            auto modules = data.GetArray();
            require(modules.Size() <= 24, L"最多保存 24 个模块");
            for (unsigned index = 0; index < modules.Size(); ++index) {
                auto item = modules.GetObjectAt(index);
                auto id = field(item, L"id");
                require(!id.empty() && locate(modules, id) == index && !clean(field(item, L"name"), 40).empty() &&
                            integer(item, L"minutes", 0, 1, 240) && integer(item, L"kind", 6, 0, 5) < 6,
                        L"流程模块无效");
            }
        } else if (key.ends_with(L"Color")) {
            auto color = field(value, L"value");
            require(color.size() == 7 && color[0] == L'#' &&
                        color.find_first_not_of(L"0123456789abcdefABCDEF", 1) == Text::npos,
                    L"颜色无效");
        } else if (key == L"CenterX" || key == L"TopFraction")
            require(data.GetNumber() >= 0 && data.GetNumber() <= 1, L"无效位置");
        else if (key == L"IslandTopGap")
            require(data.GetNumber() >= 0 && data.GetNumber() <= 24, L"无效间距");
        else if (key == L"IslandOpacity")
            require(data.GetNumber() >= 25 && data.GetNumber() <= 100, L"无效透明度");
        else if (key == L"FontSize")
            require(data.GetNumber() >= 11 && data.GetNumber() <= 20, L"无效字号");
        else if (key == L"CompactWidth" || key == L"AutoCompactMaxWidth")
            require(data.GetNumber() >= 140 && data.GetNumber() <= 480, L"胶囊宽度须在 140 和 480 之间");
        else if (key == L"OffsetMilliseconds")
            require(std::abs(data.GetNumber()) <= 5000, L"偏移量过大");
        else if (key == L"AlertTimingMultiplier")
            require(data.GetNumber() >= a11y::TimingConfig::kMinMultiplier &&
                        data.GetNumber() <= a11y::TimingConfig::kMaxMultiplier,
                    L"提示停留倍率须在 1 到 10 之间");
        if (!motion) next.SetNamedValue(key, data);
        auto layout = next.GetNamedObject(L"MusicCustomLayout");
        constexpr std::pair<View, View> styles[]{{L"TransportTheme", L"transportTheme"},
                                                 {L"ProgressBarStyle", L"barStyle"},
                                                 {L"ProgressBarThumb", L"thumbStyle"},
                                                 {L"ProgressBarThumbEnabled", L"thumbEnabled"},
                                                 {L"ProgressBarThumbSpin", L"thumbSpin"}};
        for (auto [setting, member] : styles) {
            if (key == setting) layout.SetNamedValue(member, data);
            if (key == L"MusicCustomLayout" && layout.GetNamedBoolean(L"enabled"))
                next.SetNamedValue(setting, setting == L"TransportTheme" ? str(transportTheme(field(layout, member)))
                                                                         : layout.Lookup(member));
        }
        constexpr View aliases[]{L"SystemStateHintsEnabled", L"CapsLockHintEnabled", L"NumLockHintEnabled",
                                 L"MicrophoneMuteHintEnabled", L"TouchpadHintEnabled"};
        if (std::ranges::find(aliases, key) != std::end(aliases))
            for (auto alias : aliases)
                next.SetNamedValue(alias, data);
    }
    bool resetRules =
        next.GetNamedBoolean(L"AppEntryRemindersEnabled") != config.GetNamedBoolean(L"AppEntryRemindersEnabled") ||
        next.GetNamedBoolean(L"AppUsageRemindersEnabled") != config.GetNamedBoolean(L"AppUsageRemindersEnabled") ||
        next.GetNamedBoolean(L"PauseNotifications") != config.GetNamedBoolean(L"PauseNotifications");
    if (resetRules) automation.flush();
    if (!directory.empty()) saveJson(directory / L"settings.json", next);
    if (field(value, L"key") == L"Language") {
        i18n::setLanguage(i18n::wideToUtf8(field(next, L"Language", L"auto")));
        localizeBuiltinWorkflows(next);
        if (window) PostMessageW(window, Settings::changed, 0, 0);
    }
    if (noticeKind == L"osdPreview" &&
        field(config, L"SystemStateHintPlacement") != field(next, L"SystemStateHintPlacement"))
        noticeTimer.cancel();
    auto setting = field(value, L"key");
    if ((setting.starts_with(L"Notification") && !setting.starts_with(L"NotificationHistory")) ||
        next.GetNamedBoolean(L"NotificationsEnabled") != config.GetNamedBoolean(L"NotificationsEnabled") ||
        next.GetNamedBoolean(L"PauseNotifications") != config.GetNamedBoolean(L"PauseNotifications")) {
        notifications.stop();
        if (noticeKind == L"notice" || noticeKind == L"notificationPreview") noticeTimer.cancel();
    }
    if (setting == L"DeviceRemindersEnabled" || setting == L"TodoRemindersEnabled" ||
        setting == L"NotificationsEnabled")
        sounds.poll(false);
    if (setting == L"SelectedSources" || setting == L"IgnoredSources" || setting == L"PlayerResponseMode" ||
        setting == L"BrowserMediaEnabled" || setting == L"LocalFolders" || setting == L"OnlineSongInfo" ||
        setting == L"NeteaseCdpPort") {
        auto policy = policyOf(next);
        if (*policy != *server.mediaPolicy.load()) server.mediaPolicy.store(std::move(policy));
        config = next;
        return false;
    }
    if (setting.ends_with(L"ConnectionRemindersEnabled") || setting == L"DeviceRemindersEnabled" ||
        setting == L"DeviceDisconnectRemindersEnabled" ||
        next.GetNamedBoolean(L"PauseNotifications") != config.GetNamedBoolean(L"PauseNotifications")) {
        deviceAlerts.clear();
        deviceMonitoring = false;
        telemetry.notifyDevicesReset();
        if (notice.device != DeviceKind::none) noticeTimer.cancel();
    }
    config = next;
    {
        const auto timing = timingConfig();
        const ULONGLONG now = GetTickCount64();
        server.alertAutoDismiss.store(timing.autoDismiss, std::memory_order_release);
        server.alertTimingMultiplier.store(timing.multiplier, std::memory_order_release);
        noticeTimer.updateConfig(now, timing);
        extensionFeedbackTimer.updateConfig(now, timing);
    }
    if (field(value, L"key") == L"SettingsTheme") {
        resolveSettingsDark(GetTickCount64(), true);
    }
    if (setting.starts_with(L"Clipboard")) applyClipboardPolicy();
    if (!config.GetNamedBoolean(L"NotificationHistoryEnabled"))
        for (auto& item : deliveries)
            item.record = false;
    if (field(value, L"key") == L"NotificationHistoryDays")
        notifications.prune(integer(config, L"NotificationHistoryDays", 7, 1, 30));
    if (resetRules) {
        automation.stop();
        if (noticeKind == L"rule") noticeTimer.cancel();
    }
    if (!config.GetNamedBoolean(L"FocusPauseOnLock")) resume = nullptr;
    if (!config.GetNamedBoolean(L"SystemStateHintsEnabled") || config.GetNamedBoolean(L"PauseNotifications")) {
        if (noticeKind == L"osdPreview") noticeTimer.cancel();
        micState.reset();
        touchpadState.reset();
    }
    telemetry.updateConfig(buildTelemetryConfig());
    if (config.GetNamedBoolean(L"PauseNotifications") && noticeKind == L"notificationPreview") noticeTimer.cancel();
    return true;
}

static Text centerEnvironment(const Settings& server) {
    std::unique_ptr<wchar_t, decltype(&FreeEnvironmentStringsW)> environmentBlock(GetEnvironmentStringsW(),
                                                                                  FreeEnvironmentStringsW);
    require(environmentBlock != nullptr, L"无法读取进程环境");
    std::vector<Text> entries{L"DOTISLE_CENTER_IDLE_EXIT=1", L"LYRICISLAND_NATIVE_DATA=" + server.data,
                              L"LYRICISLAND_TEST_PIPE=" + server.name};
    for (auto line = environmentBlock.get(); *line; line += wcslen(line) + 1) {
        if (_wcsnicmp(line, L"DOTISLE_CENTER_IDLE_EXIT=", wcslen(L"DOTISLE_CENTER_IDLE_EXIT=")) &&
            _wcsnicmp(line, L"LYRICISLAND_NATIVE_DATA=", wcslen(L"LYRICISLAND_NATIVE_DATA=")) &&
            _wcsnicmp(line, L"LYRICISLAND_TEST_PIPE=", wcslen(L"LYRICISLAND_TEST_PIPE=")))
            entries.emplace_back(line);
    }
    std::ranges::sort(entries, [](const Text& left, const Text& right) {
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    Text block;
    for (auto& entry : entries) {
        block += entry;
        block.push_back(0);
    }
    return block;
}

void Model::showCenter(const Object& target) {
    auto page = field(target, L"page", field(config, L"ControlCenterStartPage"));
    auto action = field(target, L"action"), id = field(target, L"id");
    if (action == L"widgetConfigure") {
        auto list = config.GetNamedArray(L"DesktopWidgets", Array{});
        require(!id.empty() && locate(list, id) < list.Size(), L"组件已移除");
        page = L"widgets";
    } else if (!action.empty()) {
        require(action == L"todoEdit" && (id.empty() || locate(tasks.todos.items, id) < tasks.todos.items.Size()),
                L"目标不存在");
        page = L"todos";
    }
    if (page.empty()) page = L"overview";
    pendingPage = page;
    pendingAction = action.empty() ? Object{nullptr} : target;
    ++pendingId;
    startCenter(false, page);
}

void Model::startCenter(bool warm, View page) {
    if (child && WaitForSingleObject(child.get(), 0) == WAIT_TIMEOUT) {
        if (!warm) {
            const DWORD pid = GetProcessId(child.get());
            if (pid != 0) {
                AllowSetForegroundWindow(pid);
            }
            if (!directory.empty()) {
                if (!page.empty()) {
                    bool safeToken = true;
                    for (wchar_t ch : page) {
                        if (!((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9') ||
                              ch == L'_' || ch == L'-')) {
                            safeToken = false;
                            break;
                        }
                    }
                    if (safeToken) {
                        std::string utf8Page;
                        utf8Page.reserve(page.size());
                        for (wchar_t ch : page)
                            utf8Page.push_back(static_cast<char>(ch));
                        const auto pageFile = directory / L"center.page";
                        HANDLE hf = CreateFileW(pageFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                        if (hf != INVALID_HANDLE_VALUE) {
                            DWORD written = 0;
                            WriteFile(hf, utf8Page.data(), static_cast<DWORD>(utf8Page.size()), &written, nullptr);
                            CloseHandle(hf);
                        }
                    }
                }
                const auto eventName = dotisle::launch::centerShowEventName(directory.wstring());
                if (HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, eventName.c_str())) {
                    SetEvent(ev);
                    CloseHandle(ev);
                }
            }
        }
        return;
    }

    require(std::filesystem::is_regular_file(center), L"缺少控制中心程序（LyricIsland.Center.exe）");
    child.reset();
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION info{};
    auto command = L"\"" + center.wstring() + L"\"";
    if (warm) {
        command += L" --warm";
    } else if (!page.empty()) {
        bool safeToken = true;
        for (wchar_t ch : page) {
            if (!((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9') ||
                  ch == L'_' || ch == L'-')) {
                safeToken = false;
                break;
            }
        }
        if (safeToken) {
            command += L" --page=" + Text(page);
        }
    }
    auto block = centerEnvironment(server);
    require(CreateProcessW(center.c_str(), command.data(), nullptr, nullptr, FALSE,
                           DETACHED_PROCESS | CREATE_UNICODE_ENVIRONMENT, block.data(), center.parent_path().c_str(),
                           &startup, &info) != FALSE,
            L"无法打开控制中心");
    CloseHandle(info.hThread);
    child.reset(info.hProcess);
}

bool Model::allowAlerts() const {
    return enabled && !server.manual && !server.fullscreen && !server.locked &&
           !config.GetNamedBoolean(L"PauseNotifications");
}

bool Model::testPipe() const {
    return server.name.starts_with(L"LyricIsland.Settings.test.");
}

void Model::track(View kind, const Activity& card, bool unread) {
    const bool alertsAllowed = allowAlerts();
    {
        unread_inbox::InboxItemInput in{};
        if (kind == L"mail" || card.detail.contains(L"邮箱")) {
            in.source = unread_inbox::InboxSource::Mail;
        } else if (kind == L"plugin" || kind == L"extension") {
            in.source = unread_inbox::InboxSource::Plugin;
        } else {
            in.source = unread_inbox::InboxSource::System;
        }
        in.appName = wideToUtf8(card.title.empty() ? Text(kind) : card.title);
        in.title = wideToUtf8(card.title);
        in.body = wideToUtf8(card.detail.empty() ? card.value : card.detail);
        in.timestampSec = static_cast<int64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count());
        in.unread = unread || !alertsAllowed;
        (void)unreadInbox.ingest(in, !alertsAllowed);
    }
    if (!alertsAllowed) return;
    if (deliveries.size() >= 16) deliveries.pop_front();
    presenting = ++sequence;
    deliveries.push_back({presenting, Text(kind), card, config.GetNamedBoolean(L"NotificationHistoryEnabled"), unread});
}

static Object widgetOptions(const Object& item) {
    auto options = item.TryLookup(L"config");
    return options && options.ValueType() == JsonValueType::Object ? options.GetObject() : Object{};
}

void Model::refreshWidgetSources() {
    const auto primary = weatherCity();
    weather.select(primary);
    desktopGpu = desktopDisk = desktopNet = desktopAudio = false;
    std::vector<Text> cities;
    if (config.GetNamedBoolean(L"WidgetSystemEnabled", true)) {
        for (auto entry : config.GetNamedArray(L"DesktopWidgets", Array{})) {
            if (entry.ValueType() != JsonValueType::Object) continue;
            auto item = entry.GetObject();
            if (item.GetNamedBoolean(L"hidden", false)) continue;
            auto kind = field(item, L"kind");
            desktopGpu |= kind == L"system" || kind == L"System" || kind == L"systemPro";
            desktopDisk |= kind == L"diskSpeed" || kind == L"system" || kind == L"System";
            desktopNet |= kind == L"netSpeed";
            desktopAudio |= kind == L"volumeSlider";
            if (kind != L"weather" && kind != L"daylight") continue;
            auto city = field(widgetOptions(item), L"city");
            if (!city.empty() && city != primary) {
                cities.push_back(city);
                otherCities[city].select(city);
            }
        }
    }
    std::erase_if(otherCities, [&](const auto& pair) { return std::ranges::find(cities, pair.first) == cities.end(); });
}

Text Model::weatherCity() const {
    auto city = field(config, L"WeatherCity");
    if (!city.empty()) return city;
    for (auto key : {L"OverviewWidgets", L"DesktopWidgets"}) {
        for (auto entry : config.GetNamedArray(key, Array{})) {
            if (entry.ValueType() != JsonValueType::Object) continue;
            auto item = entry.GetObject();
            if (field(item, L"kind") != L"weather") continue;
            city = field(widgetOptions(item), L"city");
            if (!city.empty()) return city;
        }
    }
    return {};
}

a11y::TimingConfig Model::timingConfig() const {
    return a11y::TimingConfig{
        .autoDismiss = config.GetNamedBoolean(L"AlertAutoDismissEnabled", true),
        .multiplier = a11y::clampTimingMultiplier(config.GetNamedNumber(L"AlertTimingMultiplier", 1.0)),
    };
}

void Model::applyClipboardPolicy() {
    ClipboardPolicy policy;
    policy.enabled = config.GetNamedBoolean(L"ClipboardEnabled", true);
    policy.paused = config.GetNamedBoolean(L"ClipboardPaused", false);
    policy.autoPaste = config.GetNamedBoolean(L"ClipboardAutoPaste", false);
    policy.ignoreSensitive = config.GetNamedBoolean(L"ClipboardIgnoreSensitive", true);
    policy.historyLimit = ClipboardPolicy::clampHistoryLimit(
        static_cast<size_t>(std::clamp(config.GetNamedNumber(L"ClipboardHistoryLimit", 30.), 10., 200.)));
    policy.excludedApps.clear();
    if (config.HasKey(L"ClipboardExcludedApps") &&
        config.Lookup(L"ClipboardExcludedApps").ValueType() == JsonValueType::Array) {
        for (auto entry : config.GetNamedArray(L"ClipboardExcludedApps")) {
            if (entry.ValueType() == JsonValueType::String) {
                Text app(entry.GetString());
                if (!app.empty()) policy.excludedApps.push_back(std::move(app));
            }
        }
    }
    clipboard.setPolicy(policy);
    server.clipboardCaptureEnabled.store(policy.enabled);
    server.clipboardCapturePaused.store(policy.paused);
}

void Model::saveClipboardPins() {
    if (directory.empty()) return;
    try {
        auto json = Object::Parse(winrt::to_hstring(clipboard.serializePinnedJson()));
        saveJson(directory / L"clipboard-pins.json", json);
        clipboard.savePinnedImageBlobs(directory / L"clipboard-blobs");
        dirtyClipboardPins = false;
    } catch (...) {}
}

void Model::drainClipboardCaptured() {
    std::deque<CapturedClipboard> captured;
    {
        std::scoped_lock lock(server.clipboardLock);
        captured.swap(server.clipboardCaptured);
    }
    bool recorded = false;
    for (auto& item : captured) {
        if (!item.valid) continue;
        const ClipboardEntry* res = nullptr;
        if (item.kind == ClipboardKind::files) {
            res = clipboard.recordFiles(item.files, item.privacy, item.timestampMs, item.timeLabel);
        } else if (item.kind == ClipboardKind::image) {
            res = clipboard.recordImage(item.imageWidth, item.imageHeight, item.byteSize, item.thumbWidth,
                                        item.thumbHeight, item.thumbBgra, item.dibBytes, item.privacy, item.timestampMs,
                                        item.timeLabel);
        } else {
            res = clipboard.recordText(item.text, item.privacy, item.timestampMs, item.timeLabel);
        }
        if (res) recorded = true;
    }
    if (recorded) {
        publish(false);
        SetEvent(server.wake.get());
    }
}

void Model::publish(bool animate) {
    {
        const auto timing = timingConfig();
        server.alertAutoDismiss.store(timing.autoDismiss, std::memory_order_release);
        server.alertTimingMultiplier.store(timing.multiplier, std::memory_order_release);
    }
    if (!allowAlerts()) {
        sounds.poll(false);
        deliveries.clear();
        presenting = 0;
        noticeTimer.cancel();
    }
    Activity next, todo;
    next.unreadNotificationCount = notifications.unreadCount();
    auto live = server.live.load();
    next.keepVisible = config.GetNamedBoolean(L"IslandKeepVisibleEnabled");
    next.residentShowSystem = config.GetNamedBoolean(L"IslandResidentShowSystem");
    next.hidePaused = config.GetNamedBoolean(L"HideWhenPaused");
    bool music = !live || (!live->key.empty() && (live->playing || !next.hidePaused));
    components.clear();
    if (music) components.push_back(L"music");
    running = false;
    for (auto entry : focus.timers.items) {
        auto timer = entry.GetObject();
        components.push_back(L"timer:" + field(timer, L"id"));
        running |= timer.GetNamedBoolean(L"running");
    }
    if (config.GetNamedBoolean(L"TodoIslandEnabled") && tasks.present(todo, preferred)) components.push_back(L"todos");
    bool notificationsWidgetEnabled = false;
    if (config.HasKey(L"persistent") && config.Lookup(L"persistent").ValueType() == JsonValueType::Object) {
        auto po = config.GetNamedObject(L"persistent");
        if (po.HasKey(L"widgets") && po.Lookup(L"widgets").ValueType() == JsonValueType::Array) {
            for (auto entry : po.GetNamedArray(L"widgets")) {
                if (entry.ValueType() != JsonValueType::Object) continue;
                auto wi = entry.GetObject();
                if (field(wi, L"id") == L"notifications" && wi.GetNamedBoolean(L"enabled", false)) {
                    notificationsWidgetEnabled = true;
                    break;
                }
            }
        }
    }
    if (selected == L"inbox" || next.unreadNotificationCount > 0 || notificationsWidgetEnabled) {
        components.push_back(L"inbox");
    }
    auto quotaCfg = config.GetNamedObject(L"AiQuotaMonitor", Object{});
    auto quotaSources = config.GetNamedArray(L"AiQuotaSources", Array{});
    bool showQuota = quotaCfg.GetNamedBoolean(L"enabled", false) &&
                     (quotaCfg.GetNamedBoolean(L"codex", false) || quotaCfg.GetNamedBoolean(L"claude", false) ||
                      quotaCfg.GetNamedBoolean(L"antigravity", false) || quotaCfg.GetNamedBoolean(L"cursor", false) ||
                      quotaSources.Size() > 0);
    if (showQuota) components.push_back(L"quota");
    const auto nowUnixSec =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    auto aiSessSnap = aiSessions.buildUnifiedSnapshot(quotaMonitor.quotaInputs(), nowUnixSec);
    if (aiSessions.config().enabled && (!aiSessSnap.sessions.empty() || selected == L"aiSession")) {
        components.push_back(L"aiSession");
    }
    auto imSnap = imAggregator.buildSnapshot();
    if (imAggregator.config().enabled &&
        (imSnap.totalUnread > 0 || !imSnap.conversations.empty() || selected == L"im")) {
        components.push_back(L"im");
    }
    if (selected == L"clipboard" && server.tier.load() == 0) {
        selected.clear();
    }
    if (config.GetNamedBoolean(L"ClipboardEnabled", true) && selected == L"clipboard") {
        components.push_back(L"clipboard");
    }
    extensions.appendComponents(components);
    for (const auto& cardItem : pluginCards.activeCards()) {
        components.push_back(L"pcard:" + utf8ToWide(cardItem.pluginId) + L":" + utf8ToWide(cardItem.cardId));
    }
    {
        TIME_ZONE_INFORMATION tzi{};
        const DWORD tzRes = GetTimeZoneInformation(&tzi);
        const int tzOffsetSec =
            -(tzi.Bias + (tzRes == TIME_ZONE_ID_DAYLIGHT ? tzi.DaylightBias : tzi.StandardBias)) * 60;
        const auto calSnap = calendarSync.buildSnapshot(nowUnixSec, tzOffsetSec);
        if (calendarSync.config().enabled && (calSnap.activeReminder.has_value() || selected == L"calendar:reminder")) {
            components.push_back(L"calendar:reminder");
        }
    }
    if (shelfDragActive || !shelfStore.empty()) components.push_back(L"shelf");
    bool showResident = next.keepVisible && (config.GetNamedBoolean(L"IslandResidentShowTime") ||
                                             config.GetNamedBoolean(L"IslandResidentShowSystem") ||
                                             config.GetNamedBoolean(L"IslandResidentShowDevices"));
    if (showResident) components.push_back(L"resident");
    if (config.Lookup(L"IslandModuleOrder").ValueType() == JsonValueType::Array) {
        auto order = config.GetNamedArray(L"IslandModuleOrder");
        auto rank = [&](View id) {
            if (id.starts_with(L"timer:")) id = L"focus";
            for (unsigned index = 0; index < order.Size(); ++index)
                if (order.GetStringAt(index) == id) return index;
            return order.Size();
        };
        std::stable_sort(components.begin(), components.end(),
                         [&](auto& left, auto& right) { return rank(left) < rank(right); });
    }
    if (std::ranges::find(components, selected) == components.end())
        selected = components.empty() ? L"music" : components.front();
    if (practice.active) {
        components.clear();
        components.push_back(L"practice:first");
        components.push_back(L"practice:second");
        if (selected != L"practice:first" && selected != L"practice:second") selected = L"practice:first";
        next.card = Card::clock;
        next.id = selected;
        next.title = (selected == L"practice:second") ? L"Practice B" : L"Practice A";
        if (!i18n::isEnglish()) next.title = (selected == L"practice:second") ? L"练习卡片 B" : L"练习卡片 A";
        Text curStep = practice.index < practice.steps.size() ? practice.steps[practice.index] : Text(L"done");
        next.value = i18n::tr("island.model.practice.title", L"手势实操");
        if (curStep == L"clickExpand")
            next.detail = i18n::tr("island.model.practice.clickExpand", L"点击胶囊，展开卡片");
        else if (curStep == L"hoverExpand")
            next.detail = i18n::tr("island.model.practice.hoverExpand", L"移到胶囊上，展开卡片");
        else if (curStep == L"clickCollapse")
            next.detail = i18n::tr("island.model.practice.clickCollapse", L"点击卡片空白处，收起");
        else if (curStep == L"hoverCollapse")
            next.detail = i18n::tr("island.model.practice.hoverCollapse", L"移开指针，收起卡片");
        else if (curStep == L"swipe")
            next.detail = i18n::tr("island.model.practice.wheelSwitch", L"滚动鼠标滚轮，切换练习卡片");
        else if (curStep == L"hide")
            next.detail = i18n::tr("island.model.practice.rightClickHide", L"右键点击，暂时隐藏");
        else if (curStep == L"recover")
            next.detail = i18n::tr("island.model.practice.restore", L"点击顶部蓝色边条或托盘恢复");
        else
            next.detail = i18n::tr("island.model.practice.done", L"实操完成，可在控制中心点击完成教程");
        next.keepVisible = true;
        next.hidePaused = false;
        next.dockMode = L"Top";
        next.taskbar.enabled = false;
        next.persistent.mode = persistent::Mode::ActiveOnly;
    } else if (selected == L"todos")
        next = todo;
    else if (selected == L"inbox") {
        next.card = Card::inbox;
        next.id = L"inbox";
        next.title = i18n::tr("island.card.inbox.title", L"通知收件箱");
        next.unreadNotificationCount = notifications.unreadCount();
        next.inboxRows.clear();
        const auto& items = notifications.history.items;
        next.inboxRows.reserve(items.Size());
        for (unsigned index = items.Size(); index > 0; --index) {
            auto obj = items.GetObjectAt(index - 1);
            InboxRow row;
            row.id = field(obj, L"id");
            row.appName = field(obj, L"appName");
            row.title = field(obj, L"title");
            row.body = field(obj, L"body");
            row.clock = field(obj, L"clock");
            row.sourceId = field(obj, L"sourceId");
            if (row.sourceId.empty()) row.sourceId = field(obj, L"appId");
            row.unread = obj.HasKey(L"unread") && obj.Lookup(L"unread").ValueType() == JsonValueType::Boolean &&
                         obj.GetNamedBoolean(L"unread");
            next.inboxRows.push_back(std::move(row));
        }
    } else if (selected == L"quota") {
        next.card = Card::quota;
        next.id = L"quota";
        next.title = i18n::tr("island.card.quota.title", L"AI 剩余额度");
        next.detail = i18n::tr("island.card.quota.monitoring", L"监控运行中");
        next.value = i18n::tr("island.card.quota.pendingRefresh", L"待刷新");
        next.primary = L"aiQuotaRefresh";
        next.auxiliary = L"settings";
        auto snap = quotaMonitor.snapshot(quotaCfg, quotaSources, testPipe() ? Path{} : directory);
        auto rArr = snap.GetNamedArray(L"readings", Array{});
        float lowestPct = 101.f;
        for (unsigned i = 0; i < rArr.Size() && next.quotaRows.size() < 4; ++i) {
            auto rObj = rArr.GetObjectAt(i);
            QuotaRow row;
            row.provider = field(rObj, L"provider", L"");
            row.name = field(rObj, L"name", L"AI");
            row.status = field(rObj, L"status", L"");
            if (auto fv = rObj.TryLookup(L"fiveHour"); fv && fv.ValueType() == JsonValueType::Number) {
                row.hourPct = static_cast<float>(std::clamp(fv.GetNumber(), 0.0, 100.0));
            }
            if (auto wv = rObj.TryLookup(L"weekly"); wv && wv.ValueType() == JsonValueType::Number) {
                row.weekPct = static_cast<float>(std::clamp(wv.GetNumber(), 0.0, 100.0));
            }
            float pct = row.hourPct >= 0.f ? row.hourPct : row.weekPct;
            if (pct >= 0.f) {
                row.percent = pct;
                row.detail = std::format(L"{:.0f}%", row.percent);
                if (row.percent < lowestPct) {
                    lowestPct = row.percent;
                    next.quotaFocus = next.quotaRows.size();
                    next.title = row.name;
                    next.value = row.detail;
                    next.progress = row.percent / 100.f;
                }
            } else {
                auto ms = rObj.GetNamedArray(L"metrics", Array{});
                row.detail = (ms.Size() > 0) ? field(ms.GetObjectAt(0), L"value", row.status) : row.status;
                if (lowestPct > 100.f && next.quotaRows.empty()) {
                    next.title = row.name;
                    next.value = row.detail.empty() ? i18n::tr("island.card.quota.connected", L"已连接") : row.detail;
                }
            }
            next.quotaRows.push_back(std::move(row));
        }
        if (next.quotaRows.empty()) {
            next.value = snap.GetNamedBoolean(L"pending", false)
                             ? i18n::tr("island.card.quota.reading", L"读取中")
                             : i18n::tr("island.card.quota.pendingCheck", L"待检测");
        }
    } else if (selected == L"aiSession") {
        next.card = Card::aiSession;
        next.id = L"aiSession";
        next.title = i18n::tr("island.card.aiSession.title", L"AI 会话");
        next.detail = i18n::tr("island.card.aiSession.emptyShort", L"暂无活跃会话");
        next.value = i18n::tr("island.card.aiSession.idle", L"空闲");
        next.primary = L"aiSessionAckAll";
        next.auxiliary = L"aiSessionRefresh";
        next.aiSessionActiveCount = aiSessSnap.activeCount;
        next.aiSessionApprovalCount = aiSessSnap.awaitingApprovalCount;
        next.aiSessionUnreadCount = aiSessSnap.unreadCount;
        next.aiSessionTokenBadge =
            utf8ToWide(ai_session::formatTokenCount(aiSessSnap.totalInputTokens, aiSessSnap.totalOutputTokens));
        next.aiSessionRows.clear();
        next.aiSessionRows.reserve(aiSessSnap.sessions.size());
        for (const auto& s : aiSessSnap.sessions) {
            AiSessionRow row;
            row.id = utf8ToWide(s.id);
            row.source = utf8ToWide(s.source);
            row.provider = utf8ToWide(s.provider);
            row.model = utf8ToWide(s.model);
            row.workspace = utf8ToWide(s.workspace);
            row.title = utf8ToWide(s.title);
            row.stage = utf8ToWide(s.stage);
            row.status = utf8ToWide(ai_session::statusToString(s.status));
            row.elapsedText = utf8ToWide(ai_session::formatDurationShort(s.elapsedSec));
            row.tokenSummary = utf8ToWide(ai_session::formatTokenCount(s.inputTokens, s.outputTokens));
            if (s.quota.available) {
                row.remainingQuotaPct = static_cast<float>(s.quota.remainingPct);
                if (s.quota.remainingPct >= 0.0) {
                    const auto pctStr = std::format(L"{:.0f}%", std::clamp(s.quota.remainingPct, 0.0, 100.0));
                    row.quotaSummary =
                        i18n::trFormat("island.card.aiSession.quotaLeft", L"余量 {pct}", {{L"pct", pctStr}});
                } else {
                    row.quotaSummary = utf8ToWide(s.quota.detail);
                }
            }
            row.progress = static_cast<float>(s.progress);
            row.unread = !s.acknowledged;
            row.awaitingApproval = (s.status == ai_session::SessionStatus::AwaitingApproval);
            row.canFocus = ai_session::canSessionFocusWindow(s);
            row.pid = s.approval.pid;
            row.hwnd = s.approval.hwnd;
            row.approvalId = utf8ToWide(s.approval.approvalId);
            row.approvalPrompt = utf8ToWide(s.approval.prompt);
            row.approvalCommand = utf8ToWide(s.approval.command);
            row.workingDir = utf8ToWide(s.approval.workingDir);
            next.aiSessionRows.push_back(std::move(row));
        }
        if (aiSessionFeedbackUntil > 0 && GetTickCount64() <= aiSessionFeedbackUntil) {
            next.aiSessionFeedback = aiSessionFeedback;
        } else {
            next.aiSessionFeedback.clear();
        }
        if (!next.aiSessionRows.empty()) {
            const auto& topSess = next.aiSessionRows.front();
            next.title = topSess.title.empty() ? topSess.source : topSess.title;
            next.detail = topSess.stage.empty() ? topSess.source : topSess.stage;
            next.aiSessionStatus = topSess.status;
            next.aiSessionQuotaBadge = topSess.quotaSummary;
            if (topSess.progress >= 0.f) {
                next.progress = std::clamp(topSess.progress / 100.f, 0.f, 1.f);
                next.value = std::format(L"{:.0f}% · {}", topSess.progress, topSess.elapsedText);
            } else {
                next.value = topSess.elapsedText;
            }
        }
    } else if (selected == L"im") {
        next.card = Card::im;
        next.id = L"im";
        next.title = i18n::tr("island.card.im.title", L"IM 消息聚合");
        next.detail = i18n::tr("island.card.im.emptyShort", L"暂无未读消息");
        next.value = i18n::trFormat("island.card.im.unreadCount", L"{count} 未读",
                                    {{L"count", std::to_wstring(imSnap.totalUnread)}});
        next.primary = L"imMarkAllRead";
        next.auxiliary = L"imClearRead";
        next.imTotalUnread = imSnap.totalUnread;
        next.imConversationCount = static_cast<unsigned>(imSnap.conversations.size());
        next.imPrivacyMode = imSnap.privacyMode;
        next.imRows.clear();
        next.imRows.reserve(imSnap.conversations.size());
        for (const auto& conv : imSnap.conversations) {
            ImConversationRow row;
            row.id = utf8ToWide(conv.id);
            row.sourceKey = utf8ToWide(conv.sourceKey);
            row.sourceLabel = utf8ToWide(conv.sourceLabel);
            row.conversation = utf8ToWide(conv.conversation);
            row.preview = utf8ToWide(conv.displayPreview);
            row.unreadCount = conv.unreadCount;
            row.privacyMasked = imSnap.privacyMode;
            next.imRows.push_back(std::move(row));
        }
        if (imFeedbackUntil > 0 && GetTickCount64() <= imFeedbackUntil) {
            next.imFeedback = imFeedback;
        } else {
            next.imFeedback.clear();
        }
        if (!next.imRows.empty()) {
            const auto& topConv = next.imRows.front();
            if (imSnap.privacyMode) {
                next.title = i18n::trFormat("island.card.im.newMessage", L"{source} · 新消息",
                                            {{L"source", topConv.sourceLabel}});
                next.detail = topConv.preview;
            } else {
                next.title = L"[" + topConv.sourceLabel + L"] " + topConv.conversation;
                next.detail = topConv.preview;
            }
            next.value = i18n::trFormat("island.card.im.unreadCount", L"{count} 未读",
                                        {{L"count", std::to_wstring(imSnap.totalUnread)}});
        }
    } else if (selected == L"shelf") {
        next.card = Card::shelf;
        next.id = L"shelf";
        next.title = i18n::tr("island.card.shelf.title", L"文件暂存台");
        next.value = i18n::trFormat("island.card.shelf.countCompact", L"{count} 项",
                                    {{L"count", std::to_wstring(shelfStore.size())}});
        next.detail = shelfStore.config().mode == shelf::TransferMode::Move
                          ? i18n::tr("island.card.shelf.modeMove", L"移动模式")
                          : i18n::tr("island.card.shelf.modeCopy", L"复制模式");
    } else if (selected == L"clipboard") {
        next.card = Card::clipboard;
        next.id = L"clipboard";
        next.title = i18n::tr("island.card.clipboard.title", L"剪贴板");
        next.clipboardPaused = clipboard.policy().paused;
        next.clipboardAutoPaste = clipboard.policy().autoPaste;
        next.clipboardTotalCount = static_cast<unsigned>(clipboard.totalCount());
        next.clipboardPinnedCount = static_cast<unsigned>(clipboard.pinnedCount());
        next.clipboardHotkey = field(config, L"ClipboardHotkey", L"Ctrl+Shift+V");
        next.clipboardStatus =
            next.clipboardPaused
                ? i18n::tr("island.card.clipboard.paused", L"已暂停")
                : (clipboard.totalCount() == 0 ? i18n::tr("island.card.clipboard.emptyCount", L"暂无记录")
                                               : i18n::trFormat("island.card.clipboard.count", L"{count} 条",
                                                                {{L"count", std::to_wstring(clipboard.totalCount())}}));
        next.value = next.clipboardStatus;
        next.clipboardFeedback = (clipboardFeedbackUntil > GetTickCount64()) ? clipboardFeedback : Text{};
        next.detail = clipboard.entries().empty() ? i18n::tr("island.card.clipboard.emptyHint", L"复制任意内容即可记录")
                                                  : clipboard.entries().front().preview;
        next.clipboardRows.reserve(clipboard.entries().size());
        for (const auto& entry : clipboard.entries()) {
            ClipboardRow row;
            row.id = entry.id;
            row.preview = entry.preview;
            row.badge = clipboardKindBadge(entry.kind);
            row.timeLabel = entry.timeLabel;
            row.sourceApp = entry.sourceApp;
            row.kind = entry.kind;
            row.pinned = entry.pinned;
            row.restorable = entry.isRestorable();
            row.imageWidth = entry.imageWidth;
            row.imageHeight = entry.imageHeight;
            row.thumbnailWidth = entry.thumbnailWidth;
            row.thumbnailHeight = entry.thumbnailHeight;
            row.thumbnailBgra = entry.thumbnailBgra;
            // Compact searchable text for zero-latency live filtering in Host/Renderer.
            if (entry.kind == ClipboardKind::text) {
                row.searchText = entry.fullText.size() > 512 ? entry.fullText.substr(0, 512) : entry.fullText;
            } else if (entry.kind == ClipboardKind::files) {
                for (const auto& f : entry.files) {
                    if (!row.searchText.empty()) row.searchText += L' ';
                    row.searchText += f;
                    if (row.searchText.size() > 512) break;
                }
            } else {
                row.searchText = entry.preview;
            }
            next.clipboardRows.push_back(std::move(row));
        }
    } else if (selected.starts_with(L"timer:"))
        focus.present(focus.timers.items.GetObjectAt(locate(focus.timers.items, selected.substr(6))), next);
    else if (selected == L"resident") {
        next.card = Card::clock;
        SYSTEMTIME st{};
        GetLocalTime(&st);
        static constexpr const char* weekdayKeys[]{
            "island.model.weekday.0", "island.model.weekday.1", "island.model.weekday.2", "island.model.weekday.3",
            "island.model.weekday.4", "island.model.weekday.5", "island.model.weekday.6"};
        static constexpr const wchar_t* weekdayFallbacks[]{L"周日", L"周一", L"周二", L"周三",
                                                           L"周四", L"周五", L"周六"};
        const unsigned dow = std::min<unsigned>(st.wDayOfWeek, 6);
        next.residentClock = tasks.now;
        next.residentDate = i18n::trFormat("island.model.dateFormat", L"{month}月{day}日 {weekday}",
                                           {{L"month", std::to_wstring(st.wMonth)},
                                            {L"day", std::to_wstring(st.wDay)},
                                            {L"weekday", i18n::tr(weekdayKeys[dow], weekdayFallbacks[dow])}});
        next.residentCpu = metrics.cpuPercent;
        next.residentMem = metrics.memPercent;
        if (!batteries.empty()) {
            next.residentDeviceName =
                batteries.size() > 1
                    ? i18n::trFormat("island.model.system.moreDevices", L"{name} 等 {count} 台设备",
                                     {{L"name", batteries.front().name}, {L"count", std::to_wstring(batteries.size())}})
                    : batteries.front().name;
            next.residentDeviceBattery = batteries.front().percent;
        }
        std::vector<unsigned> slots;
        if (config.GetNamedBoolean(L"IslandResidentShowTime")) slots.push_back(0);
        if (config.GetNamedBoolean(L"IslandResidentShowSystem") && metrics.memPercent >= 0) slots.push_back(1);
        if (config.GetNamedBoolean(L"IslandResidentShowDevices") && !batteries.empty()) slots.push_back(2);
        unsigned mode = slots.empty() ? 0 : slots[residentSlot % slots.size()];
        next.residentPage = mode;
        if (mode == 1) {
            next.title = i18n::tr("island.model.system.usage", L"系统占用");
            next.value = metrics.cpuPercent >= 0 ? (std::to_wstring(metrics.cpuPercent) + L"%")
                                                 : (std::to_wstring(metrics.memPercent) + L"%");
            next.detail = (metrics.cpuPercent >= 0 ? (L"CPU " + std::to_wstring(metrics.cpuPercent) + L"% · ") : L"") +
                          i18n::tr("island.card.clock.mem", L"内存") + L" " + std::to_wstring(metrics.memPercent) +
                          L"%";
        } else if (mode == 2 && !batteries.empty()) {
            const auto& bat = batteries.front();
            next.title = bat.name;
            next.value = std::to_wstring(bat.percent) + L"%";
            next.detail = i18n::tr("island.model.system.wirelessBattery", L"无线设备电量");
        } else {
            next.title = i18n::tr("island.model.system.localTime", L"本地时间");
            next.value = tasks.now;
            next.detail = tasks.today;
        }
    }
    const ULONGLONG publishNow = GetTickCount64();
    const bool alertPausedNow = server.alertPaused.load(std::memory_order_acquire);
    extensionFeedbackTimer.setPaused(publishNow, alertPausedNow);
    const bool presentedExt =
        !practice.active && (extensions.present(selected, next) || presentPluginCard(selected, next) ||
                             presentCalendarCard(selected, next));
    if (presentedExt && selected == extensionFeedbackId && extensionFeedbackTimer.active() &&
        !extensionFeedbackTimer.expired(publishNow))
        next.extensionFeedback = extensionFeedback;
    noticeTimer.setPaused(publishNow, alertPausedNow);
    if (!enabled || server.manual || server.fullscreen || server.locked || !noticeTimer.active() ||
        noticeTimer.expired(publishNow)) {
        noticeKind.clear();
        noticeTimer.cancel();
    }
    bool bottom = noticeKind == L"osdPreview" && field(config, L"SystemStateHintPlacement") == L"Bottom";
    if (bottom) animate = false;
    if (bottom) {
        auto current = server.bottom.load();
        if (!current || *current != notice) server.bottom.store(std::make_shared<Activity>(notice));
    } else {
        server.bottom.store(nullptr);
        if (!noticeKind.empty()) next = notice;
    }
    next.enabled = enabled;
    if (!deliveries.empty()) {
        const auto& expected = deliveries.back().card;
        if (expected.card == next.card && expected.id == next.id && expected.title == next.title)
            next.delivery = presenting;
        else
            presenting = 0;
    }
    next.shelfMode = shelf::modeToString(shelfStore.config().mode);
    next.shelfMaxItems = shelfStore.config().maxItems;
    next.shelfPersist = shelfStore.config().persistOnExit;
    next.shelfStatus = shelfStore.status().error.empty() ? shelfStore.status().message : shelfStore.status().error;
    next.shelfRows.clear();
    next.shelfRows.reserve(shelfStore.size());
    for (const auto& item : shelfStore.items()) {
        ShelfRow row;
        row.id = item.id;
        row.path = item.path;
        row.displayName = item.displayName;
        row.sizeText = item.isDirectory ? i18n::trFormat("island.model.shelfSummary", L"{count} 项 · {mode}",
                                                         {{L"count", std::to_wstring(item.fileCount)},
                                                          {L"mode", shelf::formatByteSize(item.sizeBytes)}})
                                        : shelf::formatByteSize(item.sizeBytes);
        row.fileCount = item.fileCount;
        row.isDirectory = item.isDirectory;
        row.missing = item.missing;
        next.shelfRows.push_back(std::move(row));
    }
    next.topmost = config.GetNamedBoolean(L"AlwaysOnTop");
    next.display = field(config, L"Display");
    next.floating = config.GetNamedBoolean(L"Floating");
    next.dockMode = field(config, L"dockMode", config.GetNamedBoolean(L"TaskbarModeEnabled") ? L"Taskbar" : L"Top");
    if (next.dockMode != L"Top" && next.dockMode != L"Side" && next.dockMode != L"Taskbar") next.dockMode = L"Top";
    // 严格互斥不变式：自由浮动开启时禁用沿屏边吸附，并避免残留 Side 态
    next.dragToSideDock = !next.floating && config.GetNamedBoolean(L"dragToSideDock", true);
    if (!next.dragToSideDock && next.dockMode == L"Side") next.dockMode = L"Top";
    {
        auto sd = config.GetNamedObject(L"sideDock", Object{});
        next.sideDock.edge = field(sd, L"edge", L"Left") == L"Right" ? L"Right" : L"Left";
        next.sideDock.yRatio = std::clamp(sd.GetNamedNumber(L"yRatio", 0.45), 0.0, 1.0);
        next.sideDock.expandTrigger = field(sd, L"expandTrigger", L"Click") == L"Hover" ? L"Hover" : L"Click";
        auto cps = field(sd, L"coverProgressStyle", L"Stroke");
        next.sideDock.coverProgressStyle = (cps == L"Wave" || cps == L"Off") ? cps : L"Stroke";
        next.sideDock.englishRotate90 = sd.GetNamedBoolean(L"englishRotate90", true);
    }
    next.taskbar.enabled = (next.dockMode == L"Taskbar") || config.GetNamedBoolean(L"TaskbarModeEnabled");
    next.taskbar.alwaysShow = config.GetNamedBoolean(L"TaskbarAlwaysShow");
    next.taskbar.transparent = field(config, L"TaskbarStyle") != L"Pill";
    next.taskbar.align = field(config, L"TaskbarDockAlign", L"Auto");
    next.taskbar.position = static_cast<float>(std::clamp(config.GetNamedNumber(L"TaskbarPosition"), 0., 100.));
    next.taskbar.width = static_cast<float>(std::clamp(config.GetNamedNumber(L"TaskbarWidth"), 220., 640.));
    {
        auto tb = config.GetNamedObject(L"taskbar", Object{});
        next.taskbar.autoAvoidIcons = tb.GetNamedBoolean(L"autoAvoidIcons", true);
        if (auto am = field(tb, L"alignMode"); !am.empty()) next.taskbar.align = am;
        if (tb.HasKey(L"positionPct"))
            next.taskbar.position = static_cast<float>(std::clamp(tb.GetNamedNumber(L"positionPct", 0.), 0., 100.));
        next.taskbar.expandTrigger = field(tb, L"expandTrigger", L"Click") == L"Hover" ? L"Hover" : L"Click";
        next.taskbar.showPlayerBadge = tb.GetNamedBoolean(L"showPlayerBadge", true);
        auto cps = field(tb, L"coverProgressStyle", L"Stroke");
        next.taskbar.coverProgressStyle = (cps == L"Wave" || cps == L"Off") ? cps : L"Stroke";
        auto nl = tb.GetNamedObject(L"noLyricDisplay", Object{});
        next.taskbar.noLyricDisplay.searching = field(nl, L"searching", L"Title");
        next.taskbar.noLyricDisplay.instrumental = field(nl, L"instrumental", L"Title");
        next.taskbar.noLyricDisplay.notFound = field(nl, L"notFound", L"Title");
        next.taskbar.noLyricDisplay.customText = field(nl, L"customText", L"");
        next.taskbar.noLyricDisplay.hideSearchingHint = nl.GetNamedBoolean(L"hideSearchingHint", false);
    }
    {
        auto idf = config.GetNamedObject(L"idleFallback", Object{});
        next.idleFallback.mode = idle::modeFromString(field(idf, L"mode", L"FallbackChain"));
        next.idleFallback.pauseGraceSeconds =
            static_cast<int>(std::clamp(idf.GetNamedNumber(L"pauseGraceSeconds", 15.), 0., 300.));
        next.idleFallback.sessionDebounceMs =
            static_cast<int>(std::clamp(idf.GetNamedNumber(L"sessionDebounceMs", 1800.), 0., 5000.));
        next.idleFallback.aiFailureTolerance =
            static_cast<int>(std::clamp(idf.GetNamedNumber(L"aiFailureTolerance", 2.), 1., 10.));
        next.idleFallback.allowWheelSwitch = idf.GetNamedBoolean(L"allowWheelSwitch", true);
    }
    // 统一空闲状态机裁决（任务栏与侧边模式共享）
    {
        idle::Inputs in{};
        in.nowMs = GetTickCount64();
        auto liveSnap = server.live.load();
        in.hasMediaSession = liveSnap && !liveSnap->key.empty();
        in.mediaPlaying = liveSnap && liveSnap->playing && !liveSnap->key.empty();
        auto aiSum = quotaMonitor.primarySummary(next.idleFallback.aiFailureTolerance);
        in.aiConfigured = aiSum.configured;
        in.aiAvailable = aiSum.available;
        in.aiConsecutiveFailures = aiSum.consecutiveFailures;
        in.aiName = aiSum.name;
        in.aiRemainingPct = aiSum.remainingPct;
        in.aiResetLabel = aiSum.resetLabel;
        for (const auto& b : batteries) {
            if (b.percent >= 0 && b.percent <= 100 && !b.name.empty()) {
                in.wirelessBatteries.push_back({b.name, b.percent});
            }
        }
        in.cpuPercent = metrics.cpuPercent;
        in.memPercent = metrics.memPercent;
        in.gpuPercent = metrics.gpuPercent;
        in.netRxKbps = metrics.netRxKbps;
        in.netTxKbps = metrics.netTxKbps;
        next.idleState = idleEngine.evaluate(next.idleFallback, in);
        lastIdleDecision = next.idleState;
    }
    next.floating = config.GetNamedBoolean(L"Floating");
    next.swipe = config.GetNamedBoolean(L"SwipeActivities");
    next.topFraction = std::clamp(config.GetNamedNumber(L"TopFraction"), 0., 1.);
    const bool configAnimationEnabled = config.GetNamedBoolean(L"Animation", true);
    const bool configReduceMotionEnabled = config.GetNamedBoolean(L"ReduceMotionEnabled", false);
    next.hideFullscreen = config.GetNamedBoolean(L"HideIslandWhenFullscreen");
    next.hoverExpand = config.GetNamedBoolean(L"HoverExpand");
    next.clickAnywhere = config.GetNamedBoolean(L"ClickAnywhereExpand");
    next.compactTranslation = config.GetNamedBoolean(L"CompactTranslation");
    next.chineseTwoLine = config.GetNamedBoolean(L"ChineseTwoLine");
    next.musicClickOpenApp = config.GetNamedBoolean(L"MusicClickOpenApp");
    next.translationButton = config.GetNamedBoolean(L"TranslationButton");
    next.notificationClickOpenApp = config.GetNamedBoolean(L"NotificationClickOpenApp");
    next.timerMonoDigits = config.GetNamedBoolean(L"TimerMonoDigits");
    next.edgeHoverReveal = config.GetNamedBoolean(L"EdgeHoverRevealEnabled");
    next.notificationsEnabled = config.GetNamedBoolean(L"NotificationsEnabled", true);
    next.pauseNotifications = config.GetNamedBoolean(L"PauseNotifications", false);
    next.autoStart = config.GetNamedBoolean(L"AutoStart", false);
    next.hiddenDisplay = field(config, L"HiddenDisplay", L"Strip");
    if (next.hiddenDisplay == L"Mini") next.hiddenDisplay = L"Strip";
    next.capsuleRadius = static_cast<float>(std::clamp(config.GetNamedNumber(L"CapsuleCornerRadius", 21.), 8., 32.));
    next.compactWidth = static_cast<float>(std::clamp(config.GetNamedNumber(L"CompactWidth"), 140., 480.));
    next.maxCompact = static_cast<float>(std::clamp(config.GetNamedNumber(L"AutoCompactMaxWidth"), 140., 480.));
    next.autoCompact = config.GetNamedBoolean(L"AutoCompactWidth");
    next.hidePaused = config.GetNamedBoolean(L"HideWhenPaused");
    next.keepVisible = config.GetNamedBoolean(L"IslandKeepVisibleEnabled");
    next.mini = false; // 已移除迷你胶囊形态
    next.translation = config.GetNamedBoolean(L"Translation");
    next.wordHighlight = config.GetNamedBoolean(L"WordHighlight");
    next.fontSize = static_cast<float>(std::clamp(config.GetNamedNumber(L"FontSize"), 11., 20.));
    auto layout = config.GetNamedObject(L"MusicCustomLayout");
    if (layout.GetNamedBoolean(L"enabled")) {
        auto geometry = layoutGeometry(layout, next.fontSize);
        if (!geometry.preset) next.panel = geometry;
    }
    next.transport = field(config, L"TransportTheme");
    next.musicLayout = field(config, L"MusicExpandedLayout", L"Console");
    next.classicMaterial = field(config, L"ClassicCapsuleMaterial", L"SmokedCrystal");
    next.islandMaterial = field(config, L"IslandMaterial", L"SmokedCrystal");
    next.miniMaterial = field(config, L"MiniMaterial", L"SmokedCrystal");
    next.popupMaterial = field(config, L"PopupMaterial", L"SmokedCrystal");
    next.colorSource = field(config, L"IslandColorSource", L"Content");
    next.acrylicCardFrost = static_cast<float>(std::clamp(config.GetNamedNumber(L"AcrylicCardFrost", 40.), 0., 100.));
    next.acrylicCardOpacity =
        static_cast<float>(std::clamp(config.GetNamedNumber(L"AcrylicCardOpacity", 60.), 0., 100.));
    next.acrylicCapsuleFrost =
        static_cast<float>(std::clamp(config.GetNamedNumber(L"AcrylicCapsuleFrost", 40.), 0., 100.));
    next.acrylicCapsuleOpacity =
        static_cast<float>(std::clamp(config.GetNamedNumber(L"AcrylicCapsuleOpacity", 0.), 0., 100.));
    next.coverBackground = config.GetNamedBoolean(L"CoverBackground", false);
    next.expandedMonet = config.GetNamedBoolean(L"ExpandedMonetEnabled", true);
    next.lyricColorFromCover = config.GetNamedBoolean(L"LyricColorFromCover", true);
    next.expandedCoverOverlay = config.GetNamedBoolean(L"ExpandedCoverOverlay", false);
    next.musicGlow = config.GetNamedBoolean(L"MusicGlowEnabled", false);
    next.timerGlow = config.GetNamedBoolean(L"TimerGlowEnabled", false);
    next.updateGlow = config.GetNamedBoolean(L"UpdateGlowEnabled", false) && updater.transferring();
    next.updateAvailable = updater.hasAvailableUpdate();
    next.updateVersion = updater.availableVersion();
    next.musicGlowMode = field(config, L"MusicGlowMode", L"Breath");
    auto parseHex = [](View hex, unsigned fallback) -> unsigned {
        if (hex.size() == 7 && hex.front() == L'#')
            return std::wcstoul(std::wstring(hex.substr(1)).c_str(), nullptr, 16) & 0xffffff;
        return fallback;
    };
    next.seedColor = parseHex(field(config, L"IslandDynamicSeedColor", L"#A9E6CD"), 0xa9e6cd);
    next.lyricColor = (next.lyricColorFromCover && next.colorSource == L"Custom")
                          ? next.seedColor
                          : parseHex(field(config, L"LyricProgressColor"), 0xddf6ff);
    next.expandedTextColor = parseHex(field(config, L"ExpandedTextColor", L"#FFFFFF"), 0xffffff);
    next.expandedComponentColor = parseHex(field(config, L"ExpandedComponentColor", L"#A9E6CD"), 0xa9e6cd);
    next.style = {field(config, L"ProgressBarStyle"), field(config, L"ProgressBarThumb"),
                  config.GetNamedBoolean(L"ProgressBarThumbEnabled"), config.GetNamedBoolean(L"ProgressBarThumbSpin"),
                  config.GetNamedBoolean(L"ProgressBarGlow")};
    next.opacity = static_cast<float>(std::clamp(config.GetNamedNumber(L"IslandOpacity"), 10., 100.) / 100);
    // 常驻模式配置反序列化（默认跟随 IslandKeepVisibleEnabled，绝不擅自常驻）
    {
        auto pcfg = persistent::Config::defaults();
        pcfg.mode = next.keepVisible ? persistent::Mode::AlwaysOn : persistent::Mode::ActiveOnly;
        if (config.HasKey(L"persistent") && config.Lookup(L"persistent").ValueType() == JsonValueType::Object) {
            auto po = config.GetNamedObject(L"persistent");
            pcfg.mode = persistent::parseMode(field(po, L"mode", next.keepVisible ? L"always_on" : L"active_only"));
            pcfg.layoutStyle = persistent::parseLayoutStyle(field(po, L"layout_style", L"inline_strip"));
            pcfg.stripStyle = persistent::parseStripStyle(field(po, L"strip_style", L"stacked"));
            pcfg.edgePeekAnchor = persistent::parseEdgeAnchor(field(po, L"edge_peek_anchor", L"top"));
            pcfg.idleContent = persistent::parseIdleContent(field(po, L"idle_content", L"clock"));
            pcfg.idleClockFormat = persistent::parseClockFormat(field(po, L"idle_clock_format", L"date_hm"));
            pcfg.stripMaxTiles = static_cast<int>(std::lround(po.GetNamedNumber(L"strip_max_tiles", 10.0)));
            pcfg.stripMaxWidth = static_cast<int>(std::lround(po.GetNamedNumber(L"strip_max_width", 960.0)));
            pcfg.stripCompressOnMedia = po.GetNamedBoolean(L"strip_compress_on_media", true);
            pcfg.avoidMaximized = po.GetNamedBoolean(L"avoid_maximized", false);
            pcfg.idleOpacity = static_cast<int>(std::lround(po.GetNamedNumber(L"idle_opacity", 55.0)));
            pcfg.expandTrigger = persistent::parseExpandTrigger(field(po, L"expand_trigger", L"hover"));
            pcfg.hoverExpandDelayMs = static_cast<int>(std::lround(po.GetNamedNumber(L"hover_expand_delay_ms", 300.0)));
            pcfg.collapseDelayMs = static_cast<int>(std::lround(po.GetNamedNumber(L"collapse_delay_ms", 450.0)));
            pcfg.wheelPagingEnabled = po.GetNamedBoolean(L"wheel_paging_enabled", true);
            pcfg.globalClickThrough = po.GetNamedBoolean(L"global_click_through", false);
            pcfg.reducedMotion = po.GetNamedBoolean(L"reduced_motion", false);
            if (po.HasKey(L"pill_bar") && po.Lookup(L"pill_bar").ValueType() == JsonValueType::Object) {
                auto pb = po.GetNamedObject(L"pill_bar");
                pcfg.pillBar.theme = persistent::parsePillBarTheme(field(pb, L"theme", L"auto"));
                pcfg.pillBar.showMedia = pb.GetNamedBoolean(L"show_media", true);
                pcfg.pillBar.monetTint = pb.GetNamedBoolean(L"monet_tint", true);
                pcfg.pillBar.mediaClickTogglePlay = pb.GetNamedBoolean(L"media_click_toggle_play", false);
                pcfg.pillBar.showCpu = pb.GetNamedBoolean(L"show_cpu", true);
                pcfg.pillBar.showGpu = pb.GetNamedBoolean(L"show_gpu", true);
                pcfg.pillBar.showMemory = pb.GetNamedBoolean(L"show_memory", true);
                pcfg.pillBar.showNetwork = pb.GetNamedBoolean(L"show_network", true);
                pcfg.pillBar.showClock = pb.GetNamedBoolean(L"show_clock", true);
                pcfg.pillBar.showWeather = pb.GetNamedBoolean(L"show_weather", true);
                pcfg.pillBar.showMic = pb.GetNamedBoolean(L"show_mic", true);
                pcfg.pillBar.showPin = pb.GetNamedBoolean(L"show_pin", true);
                if (pb.HasKey(L"group_order") && pb.Lookup(L"group_order").ValueType() == JsonValueType::Array) {
                    auto garr = pb.GetNamedArray(L"group_order");
                    std::vector<persistent::PillGroupKind> order;
                    for (uint32_t i = 0; i < garr.Size(); ++i) {
                        if (garr.GetAt(i).ValueType() == JsonValueType::String) {
                            order.push_back(persistent::parsePillGroupKind(Text(garr.GetStringAt(i))));
                        }
                    }
                    if (!order.empty()) pcfg.pillBar.groupOrder = std::move(order);
                }
            }
            if (po.HasKey(L"widgets") && po.Lookup(L"widgets").ValueType() == JsonValueType::Array) {
                auto warr = po.GetNamedArray(L"widgets");
                std::vector<persistent::WidgetEntry> parsed;
                for (uint32_t i = 0; i < warr.Size(); ++i) {
                    if (warr.GetAt(i).ValueType() != JsonValueType::Object) continue;
                    auto wi = warr.GetObjectAt(i);
                    auto wid = field(wi, L"id");
                    if (wid.empty()) continue;
                    parsed.push_back(persistent::WidgetEntry{
                        wid, wi.GetNamedBoolean(L"enabled", false),
                        persistent::parseInteractMode(field(wi, L"interact_mode", L"display_only"))});
                }
                if (!parsed.empty()) pcfg.widgets = std::move(parsed);
            }
        }
        // 常驻小条只保留「一直显示 / 关闭」两个模式，旧的贴边隐匿（EdgePeek）统一归为一直显示。
        if (pcfg.mode == persistent::Mode::EdgePeek) pcfg.mode = persistent::Mode::AlwaysOn;
        // 常驻内容不再暴露交互模式：只有「待办提醒」「AI 额度」带详情卡片，固定点一下展开；
        // 展开长条里其余内容鼠标穿透（display_only），紧凑翻页里保留翻页但不展开（page_only）。
        const bool compactPager = pcfg.layoutStyle == persistent::LayoutStyle::CompactPager;
        for (auto& w : pcfg.widgets) {
            const bool detail = w.id == L"todo" || w.id == L"ai_quota" || w.id == L"notifications";
            w.interactMode =
                detail ? persistent::InteractMode::Expandable
                       : (compactPager ? persistent::InteractMode::PageOnly : persistent::InteractMode::DisplayOnly);
        }
        pcfg.clamp();
        next.persistent = std::move(pcfg);
        // 仅由点屿自身设置（Animation / ReduceMotionEnabled / persistent.reduced_motion）控制动效，
        // 不被 Windows 性能选项 SPI_GETCLIENTAREAANIMATION 静默杀死（与 host.cpp / app_motion.go 一致）。
        next.animation =
            a11y::isAppMotionAllowed(configAnimationEnabled, configReduceMotionEnabled, next.persistent.reducedMotion);
        // 统一同步硬件遥测、麦克风、电池与 AI 额度快照供常驻拼接长条直接读取
        next.residentCpu = metrics.cpuPercent;
        next.residentCpuFreqGhz = metrics.cpuFreqGhz;
        next.residentWeatherTemp = weather.temperature();
        next.residentMem = metrics.memPercent;
        next.residentMemUsedGib = metrics.memUsedGib;
        next.residentGpu = metrics.gpuPercent;
        next.residentGpuVramGib = metrics.gpuVramUsedGib;
        next.residentNetRxKbps = metrics.netRxKbps;
        next.residentNetTxKbps = metrics.netTxKbps;
        next.residentDiskReadKbps = metrics.diskReadKbps;
        next.residentDiskWriteKbps = metrics.diskWriteKbps;
        next.residentHostBattery = metrics.hostBatteryPercent;
        next.residentHostCharging = metrics.hostBatteryCharging;
        next.residentMicMuted = metrics.micMuted;
        if (!batteries.empty()) {
            next.residentDeviceBattery = batteries.front().percent;
        }
        next.residentBatteryCharging = metrics.hostBatteryCharging;
        auto addGauge = [&](std::wstring provider, int percent) {
            if (percent < 0 || percent > 100) return;
            if (next.residentQuotaPct < 0 || percent < next.residentQuotaPct) {
                next.residentQuotaPct = percent;
                next.residentQuotaProvider = provider;
            }
            if (next.residentGauges.size() < 3) next.residentGauges.push_back({std::move(provider), percent});
        };
        if (!next.quotaRows.empty()) {
            for (const auto& q : next.quotaRows) {
                const float pct = q.hourPct < 0   ? q.weekPct
                                  : q.weekPct < 0 ? q.hourPct
                                                  : std::min(q.hourPct, q.weekPct);
                addGauge(q.provider, static_cast<int>(std::lround(pct)));
            }
        } else if (!testPipe()) {
            auto qSnap = quotaMonitor.snapshot(config.GetNamedObject(L"AiQuotaMonitor", Object{}),
                                               config.GetNamedArray(L"AiQuotaSources", Array{}), directory);
            if (qSnap && qSnap.HasKey(L"readings") && qSnap.Lookup(L"readings").ValueType() == JsonValueType::Array) {
                auto readings = qSnap.GetNamedArray(L"readings");
                for (uint32_t i = 0; i < readings.Size(); ++i) {
                    if (readings.GetAt(i).ValueType() != JsonValueType::Object) continue;
                    auto r = readings.GetObjectAt(i);
                    int rowMin = 101;
                    if (r.HasKey(L"fiveHour") && r.Lookup(L"fiveHour").ValueType() == JsonValueType::Number) {
                        rowMin = std::min(rowMin, static_cast<int>(std::lround(r.GetNamedNumber(L"fiveHour"))));
                    }
                    if (r.HasKey(L"weekly") && r.Lookup(L"weekly").ValueType() == JsonValueType::Number) {
                        rowMin = std::min(rowMin, static_cast<int>(std::lround(r.GetNamedNumber(L"weekly"))));
                    }
                    addGauge(field(r, L"provider", L""), rowMin);
                }
            }
        }
    }
    next.center = static_cast<float>(std::clamp(config.GetNamedNumber(L"CenterX"), 0., 1.));
    next.gap = static_cast<float>(std::clamp(config.GetNamedNumber(L"IslandTopGap"), 0., 24.));
    auto motion = config.GetNamedObject(L"Motion");
    next.motion.curve = curveOf(motion.TryLookup(L"Curve"));
    auto spring = safeSpringObject(motion, false);
    next.radius = static_cast<float>(std::clamp(motion.GetNamedNumber(L"Radius", 30), 8., 48.));
    next.motion.duration = std::clamp(motion.GetNamedNumber(L"Duration", 480), 250., 1200.);
    next.motion.collapse = std::clamp(motion.GetNamedNumber(L"CollapseDuration", 440), 150., 700.);
    next.motion.stiffness = std::clamp(spring.GetNamedNumber(L"Stiffness", 380), 100., 1000.);
    next.motion.mass = std::clamp(spring.GetNamedNumber(L"Mass", 0.8), 0.3, 2.);
    next.motion.damping = std::clamp(spring.GetNamedNumber(L"Damping", 28), 10., 80.);
    next.satelliteEnabled = config.GetNamedBoolean(L"IslandDualSatellite");
    if (noticeKind.empty() && components.size() > 1) {
        SatelliteEligibilityContext satCtx{};
        satCtx.musicActive = music;
        satCtx.hasTodos = todo.todoTotalCount > 0;
        satCtx.unreadNotifications = next.unreadNotificationCount;
        satCtx.quotaPercent = next.residentQuotaPct;
        satCtx.aiSessionActiveCount = aiSessSnap.activeCount + aiSessSnap.awaitingApprovalCount;
        satCtx.imUnreadCount = imSnap.totalUnread;
        satCtx.shelfItemCount = shelfStore.size();
        satCtx.calendarReminderActive =
            std::ranges::find(components, L"calendar:reminder") != components.end() && selected != L"calendar:reminder";
        satCtx.practiceActive = practice.active;
        next.secondary = selectSatelliteSecondary(components, selected, satCtx);
        if (!next.secondary.empty() && next.satelliteEnabled && !next.mini) {
            if (next.secondary.starts_with(L"timer:")) {
                const auto idx = locate(focus.timers.items, next.secondary.substr(6));
                if (idx < focus.timers.items.Size()) {
                    Activity timer;
                    focus.present(focus.timers.items.GetObjectAt(idx), timer);
                    next.satelliteLabel = timer.value;
                    if (!timer.timerIndefinite)
                        next.satellitePercent = static_cast<int>(std::lround(timer.progress * 100));
                    next.satellitePaused = !timer.running && timer.primary == L"resume";
                } else {
                    next.secondary.clear();
                }
            } else if (next.secondary == L"todos") {
                const unsigned done = std::min(todo.todoTotalCount, todo.todoDoneCount);
                const auto left = todo.todoTotalCount - done;
                next.satelliteLabel = left > 99 ? L"99+" : std::to_wstring(left);
                if (todo.todoTotalCount) next.satellitePercent = static_cast<int>(100. * done / todo.todoTotalCount);
            } else if (next.secondary == L"inbox") {
                next.satelliteLabel =
                    next.unreadNotificationCount > 99 ? L"99+" : std::to_wstring(next.unreadNotificationCount);
            } else if (next.secondary == L"quota") {
                if (next.residentQuotaPct >= 0) {
                    next.satellitePercent = next.residentQuotaPct;
                    next.satelliteLabel = L"AI";
                }
            } else if (next.secondary.starts_with(L"practice:")) {
                next.satelliteLabel = next.secondary == L"practice:first" ? L"A" : L"B";
            } else if (next.secondary.starts_with(L"plugin:") || next.secondary.starts_with(L"api:") ||
                       next.secondary.starts_with(L"pcard:")) {
                Activity extra;
                const bool presented = next.secondary.starts_with(L"pcard:")
                                           ? presentPluginCard(next.secondary, extra)
                                           : extensions.present(next.secondary, extra);
                if (presented) {
                    next.satelliteLabel = next.secondary.starts_with(L"api:") ? L"API" : L"插件";
                    if (!extra.title.empty() && extra.title.front() >= 0x4e00 && extra.title.front() <= 0x9fff)
                        next.satelliteLabel = extra.title.substr(0, 1);
                    float progress = extra.displayIndeterminate ? -1.f : extra.displayProgress;
                    for (const auto& block : extra.blocks) {
                        if (block.kind == L"progress") {
                            progress = block.value;
                            break;
                        }
                    }
                    if (progress >= 0)
                        next.satellitePercent = static_cast<int>(std::lround(std::min(1.f, progress) * 100));
                }
            } else if (next.secondary == L"calendar:reminder") {
                Activity cal;
                if (presentCalendarCard(next.secondary, cal)) {
                    next.satelliteLabel = cal.value.empty() ? L"日程" : cal.value;
                    if (cal.displayProgress >= 0.f) {
                        next.satellitePercent =
                            static_cast<int>(std::lround(std::clamp(cal.displayProgress, 0.f, 1.f) * 100.f));
                    }
                }
            } else if (next.secondary == L"aiSession") {
                if (aiSessSnap.awaitingApprovalCount > 0) {
                    next.satelliteLabel = L"!";
                } else if (aiSessSnap.activeCount > 0) {
                    next.satelliteLabel = std::to_wstring(aiSessSnap.activeCount);
                }
                if (!aiSessSnap.sessions.empty() && aiSessSnap.sessions.front().quota.available &&
                    aiSessSnap.sessions.front().quota.remainingPct >= 0.0) {
                    next.satellitePercent = static_cast<int>(
                        std::lround(std::clamp(aiSessSnap.sessions.front().quota.remainingPct, 0.0, 100.0)));
                }
            } else if (next.secondary == L"im") {
                if (imSnap.totalUnread > 0) {
                    next.satelliteLabel = persistent::formatUnreadBadge(imSnap.totalUnread);
                }
            } else if (next.secondary == L"shelf") {
                if (!shelfStore.empty()) {
                    next.satelliteLabel = std::to_wstring(shelfStore.size());
                }
            }
            if (!hasValidSatelliteContent(next.secondary, next.satelliteLabel, next.satellitePercent,
                                          next.residentQuotaPct)) {
                next.secondary.clear();
                next.satelliteLabel.clear();
                next.satellitePercent = -1;
                next.satellitePaused = false;
            }
        } else {
            next.secondary.clear();
        }
    }
    server.osdEnabled =
        config.GetNamedBoolean(L"SystemStateHintsEnabled") && !config.GetNamedBoolean(L"PauseNotifications");
    server.offset = static_cast<int>(std::clamp(config.GetNamedNumber(L"OffsetMilliseconds"), -60000., 60000.));
    auto previous = server.activity.load();
    if (!previous || *previous != next || animate) {
        server.activity.store(std::make_shared<Activity>(std::move(next)));
        PostMessageW(window, Settings::changed, animate, 0);
        SetEvent(server.wake.get());
    }
}

bool Model::resolveSettingsDark(ULONGLONG now, bool force) {
    auto theme = field(config, L"SettingsTheme");
    if (theme == L"Dark") return true;
    if (theme == L"Light") return false;
    if (force || now >= nextThemeCheck) {
        DWORD light = 1, size = sizeof(light);
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
        cachedSystemDark = (light == 0);
        nextThemeCheck = now + 5000;
        ++themeQueries;
    }
    return cachedSystemDark;
}

const Text& Model::resolveCenterFrontend(ULONGLONG now, bool force) {
    if (force || cachedCenterFrontend.empty() || now >= nextCenterCheck) {
        cachedCenterFrontend = std::filesystem::is_regular_file(center) ? L"go" : L"missing";
        nextCenterCheck = now + 5000;
        ++centerStatChecks;
    }
    return cachedCenterFrontend;
}

void Model::syncDomainRevisions() {
    auto tRev = tasks.revision();
    if (tRev != lastTasksRev) {
        lastTasksRev = tRev;
        ++revisions.todos;
        ++mutationEpoch;
    }
    auto rRev = automation.revision();
    if (rRev != lastRulesRev) {
        lastRulesRev = rRev;
        ++revisions.appRules;
        ++mutationEpoch;
    }
    auto fRev = focus.revision();
    if (fRev != lastFocusRev) {
        lastFocusRev = fRev;
        ++revisions.timers;
        ++mutationEpoch;
    }
    auto nRev = notifications.revision();
    if (nRev != lastNotifRev) {
        lastNotifRev = nRev;
        ++revisions.notifications;
        ++mutationEpoch;
    }
}

uint64_t Model::computeStateFingerprint() const {
    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ULL;
    };
    auto mixDouble = [&](double d) {
        uint64_t bits = 0;
        std::memcpy(&bits, &d, sizeof(bits));
        mix(bits);
    };
    auto mixStr = [&](View s) {
        mix(s.size());
        for (wchar_t ch : s)
            mix(static_cast<uint64_t>(ch));
    };

    mix(mutationEpoch);
    mix(revisions.todos);
    mix(revisions.appRules);
    mix(revisions.timers);
    mix(revisions.notifications);
    mix(revisions.settings);
    mix(revisions.widgets);

    // Visible Settings atomics (explicitly excluding server.frames / renderFrames).
    mix(server.visible.load() ? 1 : 0);
    mix(server.fullscreen.load() ? 1 : 0);
    mix(server.tier.load());
    mix(server.locked.load() ? 1 : 0);
    mix(server.osdEnabled.load() ? 1 : 0);
    mix(static_cast<uint64_t>(server.locks.load()));
    mix(server.bottomVisible.load() ? 1 : 0);
    mix(server.taskbarVisible.load() ? 1 : 0);
    mix(server.taskbarSuppressed.load() ? 1 : 0);
    mix(server.taskbarTopDock.load() ? 1 : 0);
    mixDouble(static_cast<double>(server.compactTarget.load()));
    mixDouble(static_cast<double>(server.compactWidth.load()));
    mix(server.generation.load());
    mix(server.liked.load() ? 1 : 0);
    mix(server.muted.load() ? 1 : 0);
    mix(server.playing.load() ? 1 : 0);
    mix(server.alternate.load() ? 1 : 0);
    mix(static_cast<uint64_t>(server.seconds.load()));
    if (server.media) {
        mix(server.media->receipt.load());
        mix(server.media->gsmtcAvailable.load() ? 1 : 0);
        mix(server.media->exclusiveAdaptersAvailable.load() ? 1 : 0);
    }

    auto act = server.activity.load();
    mix(reinterpret_cast<uintptr_t>(act.get()));
    auto live = server.live.load();
    mix(live ? 1 : 0);
    if (live) {
        mixStr(live->source);
        mixStr(live->backend);
        mix(live->failed ? 1 : 0);
        mix(live->ready ? 1 : 0);
        mix(live->playing ? 1 : 0);
        mixStr(live->title);
        mixStr(live->artist);
        mixStr(live->line);
        mix(live->canSeek ? 1 : 0);
        mix(reinterpret_cast<uintptr_t>(live->artwork.get()));
        mixDouble(live->coverVersion);
        mixDouble(live->duration);
        mixDouble(live->position);
        mixStr(live->translation);
        mixStr(live->nextLine);
        mix(live->wordStart);
        mix(live->wordEnd);
        mixDouble(live->wordFraction);
    }

    mix(enabled ? 1 : 0);
    mix(renderFaulted ? 1 : 0);
    mix(static_cast<uint64_t>(renderFaultCount));
    mixStr(renderFaultReason);
    mixStr(selected);
    mixStr(error);
    mixStr(pendingPage);
    mixDouble(pendingId);
    mix(pendingAction ? 1 : 0);
    mixStr(noticeKind);
    mix(noticeTimer.active() ? 1 : 0);
    mix(mutedCues);
    mix(static_cast<uint64_t>(hydrationDrankMl));
    mixStr(hydrationDate);
    mixStr(tasks.today);
    mixStr(tasks.now);
    mix(automation.segment);
    mixStr(automation.current);
    mix(automation.unreadable ? 1 : 0);
    mix(deviceMonitoring ? 1 : 0);
    mix(telemetryGeneration);
    mix(micState ? (*micState ? 2 : 1) : 0);
    mix(touchpadState ? (*touchpadState ? 2 : 1) : 0);
    mix(batteries.size());
    mixStr(cachedCenterFrontend);
    mix(cachedSystemDark ? 1 : 0);
    mix(static_cast<uint64_t>(metrics.cpuPercent));
    mix(static_cast<uint64_t>(metrics.memPercent));
    mix(static_cast<uint64_t>(metrics.gpuPercent));
    mix(static_cast<uint64_t>(metrics.diskPercent));
    mixDouble(metrics.diskReadKbps);
    mixDouble(metrics.diskWriteKbps);
    mixDouble(metrics.netRxKbps);
    mixDouble(metrics.netTxKbps);
    mix(static_cast<uint64_t>(metrics.hostBatteryPercent));
    mix(metrics.hostBatteryCharging ? 1 : 0);
    if (desktopAudio) {
        mix(static_cast<uint64_t>(metrics.volumeLevel));
        mix(metrics.volumeMuted ? 1 : 0);
    }
    mix(practice.active ? 1 : 0);
    mix(practice.index);
    mix(binding.active(HotkeySlot::clipboard) ? 1 : 0);
    mixStr(clipboardHotkeyError);
    mix(static_cast<uint64_t>(clipboard.totalCount()));
    mix(static_cast<uint64_t>(clipboard.pinnedCount()));
    mix(clipboard.policy().paused ? 1 : 0);
    return h;
}

uint64_t Model::refreshStateRevision() {
    syncDomainRevisions();
    if (hydrationDate != tasks.today) {
        hydrationDate = tasks.today;
        hydrationDrankMl = 0;
    }
    const auto now = GetTickCount64();
    telemetry.requestMetricsRefresh();
    resolveCenterFrontend(now);
    resolveSettingsDark(now);
    const uint64_t fp = computeStateFingerprint();
    if (!hasObservedFingerprint) {
        lastObservedFingerprint = fp;
        hasObservedFingerprint = true;
    } else if (fp != lastObservedFingerprint) {
        lastObservedFingerprint = fp;
        ++revisions.state;
    }
    return revisions.state;
}

Model::CacheStats Model::cacheStats() const {
    return CacheStats{
        tasks.listRebuilds(), automation.listRebuilds(), focus.listRebuilds(), notifications.listRebuilds(),
        themeQueries,         centerStatChecks,
    };
}

void Model::recordNotification(View kind, const Activity& card) {
    notifications.record(kind, card, tasks);
    refreshStateRevision();
}

bool Model::advanceTimersForTest(double milliseconds) {
    bool transitioned = focus.advance(milliseconds);
    refreshStateRevision();
    return transitioned;
}

void Model::invalidateDomainCaches() {
    tasks.invalidate();
    automation.invalidate();
    focus.invalidate();
    notifications.invalidate();
    refreshStateRevision();
}

void Model::snapshot(const Object& state) {
    refreshStateRevision();
    const auto now = GetTickCount64();
    extensions.snapshot(state);
    if (!centerSettings) {
        Object settings;
        for (auto pair : config)
            settings.SetNamedValue(pair.Key(), pair.Value());
        Text selectedSources;
        auto policy = server.mediaPolicy.load();
        for (const auto& source : policy->selected) {
            if (!selectedSources.empty()) selectedSources += L';';
            selectedSources += source;
        }
        settings.SetNamedValue(L"SelectedSources", str(selectedSources));
        centerSettings = settings;
    }
    state.SetNamedValue(L"settings", centerSettings);
    state.SetNamedValue(L"quickHotkey", config.Lookup(L"QuickReminderHotkey"));
    state.SetNamedValue(L"quickHotkeyActive", flag(binding.active(HotkeySlot::quickReminder)));
    state.SetNamedValue(L"islandExpandHotkey", config.Lookup(L"IslandExpandHotkey"));
    state.SetNamedValue(L"islandExpandHotkeyActive", flag(binding.active(HotkeySlot::islandExpand)));
    state.SetNamedValue(L"islandToggleVisibleHotkey", config.Lookup(L"IslandToggleVisibleHotkey"));
    state.SetNamedValue(L"islandToggleVisibleHotkeyActive", flag(binding.active(HotkeySlot::islandToggleVisible)));
    state.SetNamedValue(L"islandCycleHotkey", config.Lookup(L"IslandCycleHotkey"));
    state.SetNamedValue(L"islandCycleHotkeyActive", flag(binding.active(HotkeySlot::islandCycle)));
    state.SetNamedValue(L"clipboardHotkey", config.Lookup(L"ClipboardHotkey"));
    state.SetNamedValue(L"clipboardHotkeyActive", flag(binding.active(HotkeySlot::clipboard)));
    state.SetNamedValue(L"clipboardHotkeyError", clipboardHotkeyError.empty() ? nil() : str(clipboardHotkeyError));
    state.SetNamedValue(L"clipboardCount", num(static_cast<double>(clipboard.totalCount())));
    state.SetNamedValue(L"clipboardPinnedCount", num(static_cast<double>(clipboard.pinnedCount())));
    state.SetNamedValue(L"clipboardPaused", flag(clipboard.policy().paused));
    state.SetNamedValue(L"clipboard", clipboardSnapshot());
    state.SetNamedValue(L"unreadInbox", unreadInboxSnapshot());
    state.SetNamedValue(L"calendarSync", calendarSyncSnapshot());
    if (testPipe()) state.SetNamedValue(L"mutedCueCount", num(mutedCues));
    state.SetNamedValue(L"displays", monitors);
    state.SetNamedValue(L"multiMonitor", multiMonitorSnapshot());
    state.SetNamedValue(L"pluginCards", pluginCardsSnapshot());
    state.SetNamedValue(L"islandEnabled", flag(enabled));
    state.SetNamedValue(L"sessionLocked", flag(server.locked));
    auto osd = Object::Parse(LR"({"caps":null,"num":null,"hooked":false})");
    int bits = server.locks.load();
    if (server.osdEnabled && bits >= 0) {
        osd.SetNamedValue(L"caps", flag((bits & 1) != 0));
        osd.SetNamedValue(L"num", flag((bits & 2) != 0));
    }
    osd.SetNamedValue(L"mic", micState ? flag(*micState) : nil());
    osd.SetNamedValue(L"touch", touchpadState ? flag(*touchpadState) : nil());
    osd.SetNamedValue(L"micSupported", flag(micState.has_value()));
    osd.SetNamedValue(L"touchSupported", flag(touchpadState.has_value()));
    state.SetNamedValue(L"systemState", osd);
    // Keep background metrics fresh while Settings Center polls state without blocking IPC.
    telemetry.requestMetricsRefresh();
    Object systemMetrics;
    if (metrics.cpuPercent >= 0) systemMetrics.SetNamedValue(L"cpuPercent", num(metrics.cpuPercent));
    if (metrics.memPercent >= 0) systemMetrics.SetNamedValue(L"memoryPercent", num(metrics.memPercent));
    auto metric = [&](View key, double reading) {
        if (reading >= 0) systemMetrics.SetNamedValue(key, num(reading));
    };
    metric(L"gpuPercent", metrics.gpuPercent);
    metric(L"diskPercent", metrics.diskPercent);
    metric(L"readKiB", metrics.diskReadKbps);
    metric(L"writeKiB", metrics.diskWriteKbps);
    metric(L"rxKiB", metrics.netRxKbps);
    metric(L"txKiB", metrics.netTxKbps);
    if (desktopAudio) {
        metric(L"volume", metrics.volumeLevel);
        systemMetrics.SetNamedValue(L"muted", flag(metrics.volumeMuted));
    }
    if (metrics.memTotalGib > 0) {
        systemMetrics.SetNamedValue(L"memoryUsedGiB", num(metrics.memUsedGib));
        systemMetrics.SetNamedValue(L"memoryTotalGiB", num(metrics.memTotalGib));
        systemMetrics.SetNamedValue(L"memoryUsedGib", num(metrics.memUsedGib));
        systemMetrics.SetNamedValue(L"memoryTotalGib", num(metrics.memTotalGib));
    }
    if (metrics.hostBatteryPercent >= 0) {
        systemMetrics.SetNamedValue(L"batteryPercent", num(metrics.hostBatteryPercent));
        systemMetrics.SetNamedValue(L"externalPower", flag(metrics.hostBatteryCharging));
    }
    stats.snapshot(state);
    state.SetNamedValue(L"appRules", automation.list());
    state.SetNamedValue(L"appRuleError", automation.rules.error.empty() ? nil() : str(automation.rules.error));
    state.SetNamedValue(L"foreground", automation.foreground());
    state.SetNamedValue(L"todos", tasks.list());
    state.SetNamedValue(L"today", str(tasks.today));
    state.SetNamedValue(L"now", str(tasks.now));
    state.SetNamedValue(L"timers", focus.list());
    state.SetNamedValue(L"templates", focus.templates.items);
    state.SetNamedValue(L"focusResume", nil());
    if (resume) state.SetNamedValue(L"focusResume", resume);
    state.SetNamedValue(L"timerError", focus.timers.error.empty() ? nil() : str(focus.timers.error));
    state.SetNamedValue(L"todoError", tasks.todos.error.empty() ? nil() : str(tasks.todos.error));
    state.SetNamedValue(L"workflowTemplateError", focus.templates.error.empty() ? nil() : str(focus.templates.error));
    state.SetNamedValue(L"lastError", error.empty() ? nil() : str(error));
    {
        Object renderHealth;
        renderHealth.SetNamedValue(L"tripped", flag(renderFaulted));
        renderHealth.SetNamedValue(L"failures", num(static_cast<double>(renderFaultCount)));
        renderHealth.SetNamedValue(L"lastError", renderFaultReason.empty() ? nil() : str(renderFaultReason));
        if (!directory.empty()) {
            renderHealth.SetNamedValue(L"logPath", str((directory / L"logs" / L"island-render.log").wstring()));
        }
        state.SetNamedValue(L"renderHealth", renderHealth);
    }
    state.SetNamedValue(L"activeComponent", str(components.empty() ? L"" : selected));
    auto activity = server.activity.load();
    Object geometry;
    geometry.SetNamedValue(L"mini", flag(activity->mini));
    geometry.SetNamedValue(L"satellite", flag(activity->hasSatellite()));
    geometry.SetNamedValue(L"horizontalGestures", flag(activity->swipe));
    state.SetNamedValue(L"islandGeometry", geometry);
    auto live = server.live.load();
    if (live && !live->key.empty()) {
        Object media;
        media.SetNamedValue(L"title", str(live->title));
        media.SetNamedValue(L"artist", str(live->artist));
        media.SetNamedValue(L"playing", flag(live->playing));
        media.SetNamedValue(L"position", num(live->position));
        media.SetNamedValue(L"duration", num(live->duration));
        state.SetNamedValue(L"media", media);
    }
    if (!testPipe() && !directory.empty()) {
        auto art = live ? live->artwork : nullptr;
        if (art != lastCoverArt) {
            lastCoverArt = art;
            std::error_code ec;
            if (!lastCoverPath.empty()) {
                std::filesystem::remove(lastCoverPath, ec);
                lastCoverPath.clear();
            }
            if (art) {
                auto cacheDir = directory / L"cache";
                std::filesystem::create_directories(cacheDir, ec);
                auto nextPath = cacheDir / (L"cover-preview-" + std::to_wstring(++coverSeq) + L".png");
                if (saveCoverPreviewPng(*art, nextPath)) lastCoverPath = std::move(nextPath);
            }
        }
    }
    if (!lastCoverPath.empty()) {
        Object mp;
        mp.SetNamedValue(L"coverPath", str(lastCoverPath.wstring()));
        state.SetNamedValue(L"musicPreview", mp);
    }
    bool music = activity->card == Card::music;
    float nominal = activity->hasSatellite() ? 288.f : 250.f;
    bool measured = music && (live || !activity->autoCompact);
    state.SetNamedValue(L"compactTargetWidth", num(measured ? server.compactTarget.load() : nominal));
    state.SetNamedValue(L"compactWidth", num(measured ? server.compactWidth.load() : nominal));
    state.SetNamedValue(L"compactSecondary",
                        str(music && live && !activity->mini
                                ? live->secondaryLyric(activity->compactTranslation, activity->chineseTwoLine)
                                : View{}));
    state.SetNamedValue(L"compactHeight", num(activity->mini ? 14 : 42));
    Array list;
    for (auto& component : components)
        list.Append(str(component));
    state.SetNamedValue(L"components", list);
    state.SetNamedValue(L"pendingPage", pendingPage.empty() ? nil() : str(pendingPage));
    state.SetNamedValue(L"pendingRequestId", num(pendingId));
    if (pendingAction) state.SetNamedValue(L"pendingCenterAction", pendingAction);
    state.SetNamedValue(L"centerFrontend", str(resolveCenterFrontend(now)));
    state.SetNamedValue(L"bottomOsdVisible", flag(server.bottomVisible));
    state.SetNamedValue(L"dockMode", str(activity->dockMode));
    state.SetNamedValue(L"taskbarMode", flag(activity->taskbar.enabled));
    state.SetNamedValue(L"taskbarTransparent", flag(field(config, L"TaskbarStyle") != L"Pill"));
    state.SetNamedValue(L"taskbarVisible", flag(server.taskbarVisible));
    state.SetNamedValue(L"taskbarSuppressed", flag(server.taskbarSuppressed));
    state.SetNamedValue(L"taskbarTopDock", flag(server.taskbarTopDock));
    {
        Object idleStatus;
        idleStatus.SetNamedValue(L"aiReady", flag(activity->idleState.aiReady));
        idleStatus.SetNamedValue(L"batteryReady", flag(activity->idleState.batteryReady));
        idleStatus.SetNamedValue(L"systemReady", flag(activity->idleState.systemReady));
        const wchar_t* srcStr = L"None";
        if (activity->idleState.activeSource == idle::Source::AiQuota)
            srcStr = L"AiQuota";
        else if (activity->idleState.activeSource == idle::Source::WirelessBattery)
            srcStr = L"WirelessBattery";
        else if (activity->idleState.activeSource == idle::Source::SystemMetrics)
            srcStr = L"SystemMetrics";
        idleStatus.SetNamedValue(L"activeSource", str(srcStr));
        idleStatus.SetNamedValue(L"title", str(activity->idleState.title));
        idleStatus.SetNamedValue(L"subtitle", str(activity->idleState.subtitle));
        state.SetNamedValue(L"idleFallbackStatus", idleStatus);
    }
    Array batteryList;
    for (const auto& bat : batteries) {
        Object item;
        item.SetNamedValue(L"id", str(bat.id));
        item.SetNamedValue(L"name", str(bat.name));
        item.SetNamedValue(L"percent", num(bat.percent));
        item.SetNamedValue(L"batteryPercent", num(bat.percent));
        item.SetNamedValue(L"connected", flag(true));
        batteryList.Append(item);
    }
    state.SetNamedValue(L"deviceBatteries", batteryList);
    systemMetrics.SetNamedValue(L"wirelessDevices", batteryList);
    state.SetNamedValue(L"systemMetrics", systemMetrics);
    state.SetNamedValue(L"reminderPlugins", config.GetNamedObject(L"ReminderPlugins", Object{}));
    Object hydrationObj;
    if (hydrationDate != tasks.today) {
        hydrationDate = tasks.today;
        hydrationDrankMl = 0;
    }
    hydrationObj.SetNamedValue(L"drankMl", num(hydrationDrankMl));
    state.SetNamedValue(L"hydrationToday", hydrationObj);
    auto aiQuotaSnap =
        quotaMonitor.snapshot(config.GetNamedObject(L"AiQuotaMonitor", Object{}),
                              config.GetNamedArray(L"AiQuotaSources", Array{}), testPipe() ? Path{} : directory);
    auto aiSessionSnapObj = aiSessionSnapshot();
    if (auto sumVal = aiSessionSnapObj.TryLookup(L"summary"); sumVal && sumVal.ValueType() == JsonValueType::Object) {
        aiQuotaSnap.SetNamedValue(L"sessionSummary", sumVal.GetObject());
    }
    state.SetNamedValue(L"aiQuota", aiQuotaSnap);
    state.SetNamedValue(L"aiSessions", aiSessionSnapObj);
    state.SetNamedValue(L"imAggregator", imAggregatorSnapshot());
    auto desktop = config.GetNamedArray(L"DesktopWidgets", Array{});
    auto overview = config.GetNamedArray(L"OverviewWidgets", Array{});
    // Older centers look up weather by tile ID even for a global city.
    auto city = weatherCity();
    if (!city.empty()) {
        auto tiles = Array{};
        Object tile{nullptr};
        for (auto entry : overview) {
            if (entry.ValueType() == JsonValueType::Object && field(entry.GetObject(), L"kind") == L"weather") {
                tile = Object::Parse(entry.Stringify());
            } else
                tiles.Append(entry);
        }
        if (!tile) tile = Object::Parse(LR"({"kind":"weather","id":"overview-weather"})");
        auto options = widgetOptions(tile);
        options.SetNamedValue(L"city", str(city));
        tile.SetNamedValue(L"config", options);
        tiles.Append(tile);
        overview = tiles;
    }
    state.SetNamedValue(L"desktopWidgets", desktop);
    state.SetNamedValue(L"overviewWidgets", overview);
    {
        auto reading = weather.snapshot();
        if (reading) state.SetNamedValue(L"weather", reading);
        Object data;
        for (const auto& widgets : {overview, desktop}) {
            for (auto entry : widgets) {
                if (entry.ValueType() != JsonValueType::Object) continue;
                auto item = entry.GetObject();
                auto id = field(item, L"id");
                if (id.empty() || (field(item, L"kind") != L"weather" && field(item, L"kind") != L"daylight")) continue;
                auto requested = field(widgetOptions(item), L"city");
                auto sample = reading;
                if (!requested.empty() && requested != city) {
                    auto it = otherCities.find(requested);
                    sample = it == otherCities.end() ? Object{nullptr} : it->second.snapshot();
                }
                if (sample) data.SetNamedValue(id, sample);
            }
        }
        state.SetNamedValue(L"widgetData", data);
    }
    // 下发常驻模式完整配置对象给控制中心
    {
        const auto& pc = activity->persistent;
        Object po;
        po.SetNamedValue(L"mode", str(persistent::modeToString(pc.mode)));
        po.SetNamedValue(L"layout_style", str(persistent::layoutStyleToString(pc.layoutStyle)));
        po.SetNamedValue(L"strip_style", str(persistent::stripStyleToString(pc.stripStyle)));
        po.SetNamedValue(L"edge_peek_anchor", str(persistent::edgeAnchorToString(pc.edgePeekAnchor)));
        po.SetNamedValue(L"idle_content", str(persistent::idleContentToString(pc.idleContent)));
        po.SetNamedValue(L"idle_clock_format", str(persistent::clockFormatToString(pc.idleClockFormat)));
        po.SetNamedValue(L"strip_max_tiles", num(pc.stripMaxTiles));
        po.SetNamedValue(L"strip_compress_on_media", flag(pc.stripCompressOnMedia));
        po.SetNamedValue(L"avoid_maximized", flag(pc.avoidMaximized));
        po.SetNamedValue(L"idle_opacity", num(pc.idleOpacity));
        po.SetNamedValue(L"expand_trigger", str(persistent::expandTriggerToString(pc.expandTrigger)));
        po.SetNamedValue(L"hover_expand_delay_ms", num(pc.hoverExpandDelayMs));
        po.SetNamedValue(L"collapse_delay_ms", num(pc.collapseDelayMs));
        po.SetNamedValue(L"wheel_paging_enabled", flag(pc.wheelPagingEnabled));
        po.SetNamedValue(L"global_click_through", flag(pc.globalClickThrough));
        po.SetNamedValue(L"reduced_motion", flag(pc.reducedMotion));
        {
            Object pb;
            pb.SetNamedValue(L"theme", str(persistent::pillBarThemeToString(pc.pillBar.theme)));
            pb.SetNamedValue(L"show_media", flag(pc.pillBar.showMedia));
            pb.SetNamedValue(L"monet_tint", flag(pc.pillBar.monetTint));
            pb.SetNamedValue(L"media_click_toggle_play", flag(pc.pillBar.mediaClickTogglePlay));
            pb.SetNamedValue(L"show_cpu", flag(pc.pillBar.showCpu));
            pb.SetNamedValue(L"show_gpu", flag(pc.pillBar.showGpu));
            pb.SetNamedValue(L"show_memory", flag(pc.pillBar.showMemory));
            pb.SetNamedValue(L"show_network", flag(pc.pillBar.showNetwork));
            pb.SetNamedValue(L"show_clock", flag(pc.pillBar.showClock));
            pb.SetNamedValue(L"show_weather", flag(pc.pillBar.showWeather));
            pb.SetNamedValue(L"show_mic", flag(pc.pillBar.showMic));
            pb.SetNamedValue(L"show_pin", flag(pc.pillBar.showPin));
            Array ga;
            for (auto g : pc.pillBar.groupOrder) {
                ga.Append(str(persistent::pillGroupKindToString(g)));
            }
            pb.SetNamedValue(L"group_order", ga);
            po.SetNamedValue(L"pill_bar", pb);
        }
        state.SetNamedValue(L"residentCpu", num(activity->residentCpu));
        state.SetNamedValue(L"residentCpuFreqGhz", num(activity->residentCpuFreqGhz));
        state.SetNamedValue(L"residentGpu", num(activity->residentGpu));
        state.SetNamedValue(L"residentGpuVramGib", num(activity->residentGpuVramGib));
        state.SetNamedValue(L"residentMem", num(activity->residentMem));
        state.SetNamedValue(L"residentMemUsedGib", num(activity->residentMemUsedGib));
        state.SetNamedValue(L"residentNetTxKbps", num(activity->residentNetTxKbps));
        state.SetNamedValue(L"residentNetRxKbps", num(activity->residentNetRxKbps));
        state.SetNamedValue(L"residentWeatherTemp", num(activity->residentWeatherTemp));
        state.SetNamedValue(L"residentMicMuted", flag(activity->residentMicMuted));
        Array wa;
        for (const auto& w : pc.widgets) {
            Object wi;
            wi.SetNamedValue(L"id", str(w.id));
            wi.SetNamedValue(L"enabled", flag(w.enabled));
            wi.SetNamedValue(L"interact_mode", str(persistent::interactModeToString(w.interactMode)));
            wa.Append(wi);
        }
        po.SetNamedValue(L"widgets", wa);
        state.SetNamedValue(L"persistent", po);
    }
    state.SetNamedValue(L"version", str(L"5.6.3"));
    state.SetNamedValue(L"bundleVersion", str(L"5.6.3"));
    state.SetNamedValue(L"processId", num(GetCurrentProcessId()));
    state.SetNamedValue(L"updateChannel", str(field(config, L"UpdateChannel", L"stable")));
    state.SetNamedValue(L"updateSource", str(field(config, L"UpdateSource", L"gitcode")));
    state.SetNamedValue(L"softwareUpdate", updater.snapshot());
    state.SetNamedValue(L"updateGlowActive", flag(activity->updateGlow));
    if (practice.active) {
        state.SetNamedValue(L"gesturePractice", practice.state());
    }
    if (!cachedCapabilities) {
        cachedCapabilities = Object::Parse(kDefaultCapabilitiesJson);
    }
    const bool gsmtcOk = server.media ? server.media->gsmtcAvailable.load(std::memory_order_relaxed) : true;
    const bool exclusiveOk = server.media ? server.media->exclusiveAdaptersAvailable.load(std::memory_order_relaxed)
                                          : hasSupportedDesktopFallbackSource(server.mediaPolicy.load().get());
    const auto mediaCaps = computeMediaCapabilities(gsmtcOk, exclusiveOk);
    cachedCapabilities.SetNamedValue(L"gsmtc", flag(mediaCaps.gsmtc));
    cachedCapabilities.SetNamedValue(L"exclusiveAdapters", flag(mediaCaps.exclusiveAdapters));
    state.SetNamedValue(L"capabilities", cachedCapabilities);
    state.SetNamedValue(L"shelf", shelfSnapshot());
    state.SetNamedValue(L"deviceMonitoring", flag(deviceMonitoring));
    state.SetNamedValue(L"deviceVisible",
                        flag(notice.device != DeviceKind::none && !noticeKind.empty() && server.visible));
    state.SetNamedValue(L"osdVisible", flag(server.bottomVisible ||
                                            (noticeKind == L"osdPreview" && !server.bottom.load() && server.visible)));
    state.SetNamedValue(L"notificationVisible",
                        flag((noticeKind == L"notificationPreview" || noticeKind == L"notice") && server.visible));
    state.SetNamedValue(L"notificationState", notifications.status());
    state.SetNamedValue(L"notificationHistory", notifications.list());
    state.SetNamedValue(L"unreadNotificationCount", num(notifications.unreadCount()));
    auto historyError = notifications.history.error.empty() ? notifications.failure : notifications.history.error;
    state.SetNamedValue(L"historyError", historyError.empty() ? nil() : str(historyError));
    state.SetNamedValue(L"capsuleAlertVisible",
                        flag((noticeKind == L"devicePreview" || noticeKind == L"device") && server.visible));
    state.SetNamedValue(L"settingsDark", flag(resolveSettingsDark(now)));
}

void Model::session(bool lock, const Object& value, const Object& response) {
    require(config.GetNamedBoolean(L"FocusPauseOnLock"), L"锁屏暂停专注已关闭");
    auto next = Array::Parse(focus.timers.items.Stringify());
    if (lock)
        ++generation;
    else
        require(!server.locked && resume && value.GetNamedNumber(L"generation", -1) == generation, L"锁屏请求已失效");
    auto reason = std::format(L"lock:{}", generation);
    Array ids, remaining;
    auto requested = lock ? Array{} : value.GetNamedArray(L"ids");
    for (auto entry : next) {
        auto timer = entry.GetObject();
        if (lock) {
            if (field(timer, L"mode") != L"pomodoro" || field(timer, L"phase") != L"focus" ||
                !timer.GetNamedBoolean(L"running"))
                continue;
        } else {
            if (field(timer, L"pauseReason") != reason) continue;
            bool found = false;
            for (auto id : requested)
                if (id.GetString() == timer.GetNamedString(L"id")) found = true;
            if (!found) {
                remaining.Append(timer.Lookup(L"id"));
                continue;
            }
        }
        ids.Append(timer.Lookup(L"id"));
        timer.SetNamedValue(L"running", flag(!lock));
        timer.SetNamedValue(L"pauseReason", lock ? str(reason) : nil());
        timer.SetNamedValue(L"revision", num(timer.GetNamedNumber(L"revision") + 1));
    }
    require(lock || ids.Size(), L"没有可恢复的专注");
    if (ids.Size()) {
        focus.timers.commit(next);
        focus.invalidate();
    }
    if (lock) remaining = ids;
    resume = nullptr;
    if (remaining.Size()) {
        resume = Object{};
        resume.SetNamedValue(L"ids", remaining);
        resume.SetNamedValue(L"generation", num(generation));
        resume.SetNamedValue(L"prompted", flag(false));
    }
    response.SetNamedValue(L"resumed", ids);
    response.SetNamedValue(L"timers", focus.list());
}

void Model::preview(View command, const Object& value) {
    require(enabled && !server.manual && !server.locked && !server.fullscreen, L"灵动岛已暂停提示");
    Activity card;
    card.card = Card::notice;
    auto kind = field(value, L"kind");
    if (command == L"osdPreview") {
        require(server.osdEnabled, L"系统提示已关闭");
        card.title = kind == L"num"        ? i18n::tr("island.model.system.numLock", L"小键盘锁定")
                     : kind == L"mic"      ? i18n::tr("island.model.system.mic", L"麦克风")
                     : kind == L"touchpad" ? i18n::tr("island.model.system.touchpad", L"触控板")
                                           : i18n::tr("island.model.system.capsLock", L"大写锁定");
        bool on = value.GetNamedBoolean(L"on", true);
        card.value = kind == L"mic" ? (on ? i18n::tr("island.model.system.muted", L"已静音")
                                          : i18n::tr("island.model.system.unmuted", L"已取消静音"))
                                    : (on ? i18n::tr("island.model.system.enabled", L"已开启")
                                          : i18n::tr("island.model.system.disabled", L"已关闭"));
        card.running = on;
    } else if (command == L"devicePreview") {
        require(config.GetNamedBoolean(L"DeviceRemindersEnabled") && !config.GetNamedBoolean(L"PauseNotifications"),
                L"设备提醒已关闭");
        card = deviceCard(previewKind(kind), {}, value.GetNamedBoolean(L"connected", true));
    } else {
        require(config.GetNamedBoolean(L"NotificationsEnabled") && !config.GetNamedBoolean(L"PauseNotifications"),
                L"通知已暂停");
        card.title = i18n::tr("island.card.notice.previewTitle", L"点屿 · 通知预览");
        card.value = tasks.now;
    }
    card.detail = i18n::tr("island.card.notice.simulatedTitle", L"模拟提示");
    notice = std::move(card);
    noticeKind = command;
    noticeTimer.start(GetTickCount64(), 3000, timingConfig(), server.alertPaused.load(std::memory_order_acquire));
}

void Model::dispatch(View command, const IJsonValue& payload, const Object& response) {
    const uint64_t beforeMutationEpoch = mutationEpoch;
    struct WakeGuard {
        Model& self;
        uint64_t before;
        ~WakeGuard() {
            if (self.mutationEpoch != before && self.server.wake) SetEvent(self.server.wake.get());
        }
    } wakeGuard{*this, beforeMutationEpoch};
    if (command == L"checkUpdate") command = L"updateCheck";
    if (command == L"updateApply") command = L"updateInstall";
    auto value = payload && payload.ValueType() == JsonValueType::Object ? payload.GetObject() : Object{};
    if (command == L"pluginActionInvoke") {
        auto pluginId = field(value, L"pluginId"), surface = field(value, L"surface"), id = field(value, L"actionId");
        auto action = extensions.action(pluginId, surface, id);
        auto args = action.GetNamedValue(L"value");
        if (field(action, L"type") == L"event")
            extensions.recordAction(pluginId, surface, id, args);
        else
            dispatch(field(action, L"command"), args, response);
        response.SetNamedValue(L"message", str(L"插件操作已提交"));
        SetEvent(server.wake.get());
        return;
    }
    if (command == L"media") {
        auto current = server.live.load();
        auto action = field(value, L"action");
        auto control = action == L"toggle"     ? Control::play
                       : action == L"previous" ? Control::previous
                       : action == L"next"     ? Control::next
                       : action == L"seek"     ? Control::seek
                                               : Control::none;
        auto seconds = value.GetNamedNumber(L"seconds", control == Control::seek ? -1. : 0.);
        require(current && server.media && control != Control::none && std::isfinite(seconds) && seconds >= 0,
                L"当前没有可操作的媒体会话或参数无效");
        auto id = server.media->enqueue(control, *current, seconds);
        require(id != 0, L"媒体命令被拒绝");
        response.SetNamedValue(L"pending", flag(true));
        response.SetNamedValue(L"commandId", num(static_cast<double>(id)));
        return;
    }
    if (command == L"apiDisplayStatus" || command == L"apiDisplaySet" || command == L"apiDisplayRemove") {
        auto now = GetTickCount64();
        bool refreshed = extensions.expireDisplays(now);
        extensions.display(command, value, response);
        if (command == L"apiDisplaySet" && value.GetNamedBoolean(L"activate", true) && !practice.active) {
            selected = L"api:" + field(value, L"id");
        }
        if (refreshed || command != L"apiDisplayStatus") {
            publish(false);
            SetEvent(server.wake.get());
        }
        response.SetNamedValue(L"selectedComponent", str(selected));
        response.SetNamedValue(L"islandVisible", flag(server.visible.load()));
        return;
    }
    if (command == L"apiDisplayChoice") {
        extensions.chooseDisplay(value, response);
        response.SetNamedValue(L"message", str(L"已记录选项"));
        SetEvent(server.wake.get());
        return;
    }
    if (command == L"pluginInstall" || command == L"pluginEnable" || command == L"pluginRemove") {
        extensions.change(command, value, response);
        telemetry.updateConfig(buildTelemetryConfig());
        publish(false);
        SetEvent(server.wake.get());
        return;
    }
    if (command == L"getMultiMonitorState") {
        refreshDisplays();
        response.SetNamedValue(L"multiMonitor", multiMonitorSnapshot());
        return;
    }
    if (command == L"setMultiMonitorConfig") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        const std::string rawJson = wideToUtf8(Text(value.Stringify()));
        auto nextCfg = multi_monitor::parseConfigJson(rawJson, multiMonitor.config());
        multiMonitor.setConfig(nextCfg);
        publishMultiMonitorPlan();
        auto nextSettings = Object::Parse(config.Stringify());
        nextSettings.SetNamedValue(
            L"multiMonitor", Object::Parse(utf8ToWide(multi_monitor::serializeConfigJson(multiMonitor.config()))));
        if (!directory.empty()) saveJson(directory / L"settings.json", nextSettings);
        config = nextSettings;
        markSettingsChanged();
        publish(false);
        SetEvent(server.wake.get());
        response.SetNamedValue(L"multiMonitor", multiMonitorSnapshot());
        return;
    }
    if (command == L"setMonitorPolicy") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        multi_monitor::MonitorIslandPolicy policy{};
        policy.monitorId = wideToUtf8(field(value, L"monitorId"));
        require(!policy.monitorId.empty(), L"缺少显示器 ID");
        auto cur = multiMonitor.config().policyFor(policy.monitorId);
        policy = cur;
        if (value.HasKey(L"enabled")) policy.enabled = value.GetNamedBoolean(L"enabled", cur.enabled);
        if (value.HasKey(L"anchor"))
            policy.anchor = multi_monitor::parseIslandAnchor(wideToUtf8(field(value, L"anchor")), cur.anchor);
        if (value.HasKey(L"offsetX"))
            policy.offsetX = static_cast<std::int32_t>(std::llround(value.GetNamedNumber(L"offsetX", cur.offsetX)));
        if (value.HasKey(L"offsetY"))
            policy.offsetY = static_cast<std::int32_t>(std::llround(value.GetNamedNumber(L"offsetY", cur.offsetY)));
        if (value.HasKey(L"visibility"))
            policy.visibility =
                multi_monitor::parseVisibilityRule(wideToUtf8(field(value, L"visibility")), cur.visibility);
        if (value.HasKey(L"syncMode"))
            policy.syncMode = multi_monitor::parseCardSyncMode(wideToUtf8(field(value, L"syncMode")), cur.syncMode);
        if (value.HasKey(L"cardWhitelist") && value.Lookup(L"cardWhitelist").ValueType() == JsonValueType::Array) {
            policy.cardWhitelist.clear();
            for (auto item : value.GetNamedArray(L"cardWhitelist")) {
                if (item.ValueType() == JsonValueType::String) {
                    policy.cardWhitelist.push_back(wideToUtf8(Text(item.GetString())));
                }
            }
        }
        multiMonitor.upsertPolicy(std::move(policy));
        publishMultiMonitorPlan();
        auto nextSettings = Object::Parse(config.Stringify());
        nextSettings.SetNamedValue(
            L"multiMonitor", Object::Parse(utf8ToWide(multi_monitor::serializeConfigJson(multiMonitor.config()))));
        if (!directory.empty()) saveJson(directory / L"settings.json", nextSettings);
        config = nextSettings;
        markSettingsChanged();
        publish(false);
        SetEvent(server.wake.get());
        response.SetNamedValue(L"multiMonitor", multiMonitorSnapshot());
        return;
    }
    if (command == L"listPluginCards") {
        pluginCards.expireCards(static_cast<std::int64_t>(GetTickCount64()));
        response.SetNamedValue(L"pluginCards", pluginCardsSnapshot());
        return;
    }
    if (command == L"reloadPlugins") {
        if (!directory.empty()) {
            pluginCards.discoverFromDirectory(directory);
        }
        markStateChanged();
        publish(false);
        SetEvent(server.wake.get());
        response.SetNamedValue(L"pluginCards", pluginCardsSnapshot());
        return;
    }
    if (command == L"setPluginEnabled") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        const std::string pluginId = wideToUtf8(field(value, L"pluginId", field(value, L"id")));
        const bool enableFlag = value.GetNamedBoolean(L"enabled", true);
        std::string errMsg;
        const bool ok = pluginCards.setPluginEnabled(pluginId, enableFlag, &errMsg);
        const std::wstring errWide = utf8ToWide(errMsg);
        require(ok, errWide.empty() ? L"更新插件启用状态失败" : errWide.c_str());
        auto nextSettings = Object::Parse(config.Stringify());
        nextSettings.SetNamedValue(
            L"plugins", Object::Parse(utf8ToWide(plugin_cards::serializeSettingsJson(pluginCards.settings()))));
        if (!directory.empty()) saveJson(directory / L"settings.json", nextSettings);
        config = nextSettings;
        markSettingsChanged();
        publish(false);
        SetEvent(server.wake.get());
        response.SetNamedValue(L"pluginCards", pluginCardsSnapshot());
        return;
    }
    if (command == L"pushPluginCard") {
        plugin_cards::PluginCardPayload cardPayload{};
        std::string errMsg;
        const std::string rawJson = wideToUtf8(Text(value.Stringify()));
        bool ok = plugin_cards::parseCardPayloadJson(rawJson, cardPayload, &errMsg);
        if (ok) {
            ok = pluginCards.pushCard(std::move(cardPayload), static_cast<std::int64_t>(GetTickCount64()), &errMsg);
        }
        const std::wstring errWide = utf8ToWide(errMsg);
        require(ok, errWide.empty() ? L"推送插件卡片失败" : errWide.c_str());
        if (value.GetNamedBoolean(L"activate", false) && !practice.active) {
            selected = L"pcard:" + field(value, L"pluginId") + L":" + field(value, L"cardId", field(value, L"id"));
        }
        markStateChanged();
        publish(false);
        SetEvent(server.wake.get());
        response.SetNamedValue(L"pluginCards", pluginCardsSnapshot());
        return;
    }
    if (command == L"removePluginCard") {
        const std::string pluginId = wideToUtf8(field(value, L"pluginId"));
        const std::string cardId = wideToUtf8(field(value, L"cardId", field(value, L"id")));
        const bool removed = pluginCards.removeCard(pluginId, cardId);
        markStateChanged();
        publish(false);
        SetEvent(server.wake.get());
        response.SetNamedValue(L"removed", flag(removed));
        response.SetNamedValue(L"pluginCards", pluginCardsSnapshot());
        return;
    }
    if (command == L"invokePluginCardAction") {
        const std::string pluginId = wideToUtf8(field(value, L"pluginId"));
        const std::string cardId = wideToUtf8(field(value, L"cardId"));
        const std::string actionId = wideToUtf8(field(value, L"actionId"));
        const std::string payloadStr = wideToUtf8(field(value, L"payload"));
        std::string errMsg;
        auto evt = pluginCards.triggerAction(pluginId, cardId, actionId, static_cast<std::int64_t>(GetTickCount64()),
                                             payloadStr, &errMsg);
        const std::wstring errWide = utf8ToWide(errMsg);
        require(evt.has_value(), errWide.empty() ? L"触发插件卡片动作失败" : errWide.c_str());
        markStateChanged();
        response.SetNamedValue(L"sequence", num(static_cast<double>(evt->sequence)));
        response.SetNamedValue(L"pluginCards", pluginCardsSnapshot());
        return;
    }
    if (command == L"overviewWidgetSet" && field(value, L"kind") == L"weather") {
        auto city = clean(field(value.GetNamedObject(L"config"), L"city"), 100);
        require(!city.empty(), L"请输入城市名称");
        value = Object{};
        value.SetNamedValue(L"key", str(L"WeatherCity"));
        value.SetNamedValue(L"value", str(city));
        command = L"update";
    }
    if (command == L"soundPreview" || command == L"deviceSoundPreview") {
        require(allowAlerts(), L"灵动岛已暂停提示");
        auto category = command == L"deviceSoundPreview"        ? L"Device"
                        : value.GetNamedBoolean(L"todo", false) ? L"Todo"
                                                                : L"Notification";
        sounds.play(config, category, testPipe(), value);
        if (testPipe()) response.SetNamedValue(L"mutedForTest", flag(true));
        return;
    }
    if (command == L"islandPreview" || command == L"playbackProgressPreview" || command == L"musicLayoutPreview") {
        bool bar = command == L"playbackProgressPreview";
        bool layout = command == L"musicLayoutPreview";
        require((layout || bar || server.visible) && !server.manual && !server.fullscreen && !server.locked,
                L"当前没有可预览的内容");
        auto request = std::make_shared<Settings::Preview>();
        if (layout) {
            validateLayout(value);
            auto sample = std::make_shared<Activity>(*server.activity.load());
            sample->card = Card::music;
            auto geometry = layoutGeometry(value, sample->fontSize);
            sample->panel.reset();
            if (value.GetNamedBoolean(L"enabled")) {
                if (!geometry.preset) sample->panel = geometry;
                sample->transport = transportTheme(field(value, L"transportTheme"));
                sample->style = {field(value, L"barStyle"), field(value, L"thumbStyle"),
                                 value.GetNamedBoolean(L"thumbEnabled"), value.GetNamedBoolean(L"thumbSpin"),
                                 sample->style.glow};
            }
            request->layout = sample;
            auto live = server.live.load();
            response.SetNamedValue(L"elements", layoutElements(geometry));
            response.SetNamedValue(L"hasTrack", flag(!live || !live->key.empty()));
        }
        if (bar) {
            auto& options = request->progress.emplace();
            options.width = std::clamp(integer(value, L"width", 360, 0, UINT_MAX), 80u, 1200u);
            options.ink = integer(value, L"ink", options.ink, 0, UINT_MAX) & 0xffffff;
            options.rail = integer(value, L"rail", options.rail, 0, UINT_MAX) & 0xffffff;
            options.animate = value.GetNamedBoolean(L"animate", true);
            options.style = {field(value, L"bar", L"Normal"), field(value, L"thumb", L"Pill"),
                             value.GetNamedBoolean(L"thumbOn", false), value.GetNamedBoolean(L"spin", false),
                             value.GetNamedBoolean(L"glow", false)};
            validateProgress(L"ProgressBarStyle", options.style.bar);
            if (options.style.enabled) validateProgress(L"ProgressBarThumb", options.style.thumb);
        }
        request->mini = value.GetNamedBoolean(L"mini", server.activity.load()->mini);
        request->gap = layout ? 0.f : static_cast<float>(std::clamp(value.GetNamedNumber(L"gap", 0), 0., 24.));
        request->mode = layout ? 2 : integer(value, L"mode", 0, 0, 2);
        auto radius = value.GetNamedNumber(L"radius", server.activity.load()->radius);
        if (request->mode == 2) request->radius = static_cast<float>(std::clamp(radius, 8., 48.));
        if (request->mode == 1) {
            auto current = server.activity.load();
            require(!request->mini && !current->secondary.empty() &&
                        value.GetNamedBoolean(L"dual", current->satelliteEnabled),
                    L"当前没有同时活动的卫星岛");
        }
        auto future = request->image.get_future();
        server.preview.store(request);
        require(PostMessageW(window, Settings::previewMessage, 0, 0) &&
                    future.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
                L"预览超时");
        auto png = future.get();
        require(!png.empty(), L"预览不可用");
        response.SetNamedValue(L"width", num(bar ? request->progress->width : layout ? 404 : previewWidth));
        response.SetNamedValue(L"height", num(bar ? 28 : layout ? 168 : canvasHeight));
        response.SetNamedValue(L"padding", num(layout ? layoutPadding : 0));
        response.SetNamedValue(L"png", str(png));
        return;
    }
    if (command == L"todos") {
        response.SetNamedValue(L"todos", tasks.list());
        response.SetNamedValue(L"today", str(tasks.today));
        return;
    }
    if (command == L"historyClear") {
        auto kind = field(value, L"kind");
        require(!value.HasKey(L"kind") || value.Lookup(L"kind").ValueType() == JsonValueType::String,
                L"未知的通知分类");
        notifications.clear(kind);
        for (auto& item : deliveries)
            if (kind.empty() || item.kind == kind) item.record = false;
        response.SetNamedValue(L"history", notifications.list());
        response.SetNamedValue(L"unreadCount", num(notifications.unreadCount()));
        response.SetNamedValue(L"message", str(L"已清除通知历史"));
        publish(false);
        refreshStateRevision();
        SetEvent(server.wake.get());
        return;
    }
    if (command == L"historyMarkRead") {
        auto id = field(value, L"id");
        if (id.empty() && payload && payload.ValueType() == JsonValueType::String) id = Text(payload.GetString());
        require(!id.empty(), L"缺少通知标识");
        notifications.markRead(id);
        response.SetNamedValue(L"history", notifications.list());
        response.SetNamedValue(L"unreadCount", num(notifications.unreadCount()));
        publish(false);
        refreshStateRevision();
        SetEvent(server.wake.get());
        return;
    }
    if (command == L"historyMarkAllRead") {
        notifications.markAllRead();
        unreadInbox.markAllRead(&imAggregator);
        response.SetNamedValue(L"history", notifications.list());
        response.SetNamedValue(L"unreadCount", num(notifications.unreadCount()));
        response.SetNamedValue(L"unreadInbox", unreadInboxSnapshot());
        publish(false);
        refreshStateRevision();
        SetEvent(server.wake.get());
        return;
    }
    if (command == L"historyDismiss") {
        auto id = field(value, L"id");
        if (id.empty() && payload && payload.ValueType() == JsonValueType::String) id = Text(payload.GetString());
        require(!id.empty(), L"缺少通知标识");
        notifications.dismiss(id);
        response.SetNamedValue(L"history", notifications.list());
        response.SetNamedValue(L"unreadCount", num(notifications.unreadCount()));
        publish(false);
        refreshStateRevision();
        SetEvent(server.wake.get());
        return;
    }
    if (command == L"notificationRecheck") {
        notifications.recheck();
        if (server.media && !testPipe() && config.GetNamedBoolean(L"NotificationsEnabled") &&
            !config.GetNamedBoolean(L"PauseNotifications")) {
            notifications.poll(config, GetTickCount64());
        }
        publish();
        response.SetNamedValue(L"notificationState", notifications.status());
        SetEvent(server.wake.get());
        return;
    }
    if (command == L"foregroundInfo") {
        for (auto item : automation.foreground())
            response.SetNamedValue(item.Key(), item.Value());
        return;
    }
    if (command == L"appRuleSave" || command == L"appRuleAction" || command == L"appRuleClearUsage") {
        automation.operate(command, value, response);
        if (noticeKind == L"rule" && (notice.id == field(value, L"id") || command == L"appRuleClearUsage"))
            noticeTimer.cancel();
    } else if (command == L"quickReminderPreview" || command == L"quickReminderCommit") {
        tasks.quick(command, value, response);
        if (command == L"quickReminderPreview") return;
        nextReminder = 0;
    } else if (command == L"todoSave" || command == L"todoRestore" || command == L"todoComplete" ||
               command == L"todoDelete" || command == L"todoSnooze") {
        if (command == L"todoSave" && !value.HasKey(L"color"))
            value.SetNamedValue(L"color", config.Lookup(L"TodoDefaultColor"));
        tasks.operate(command, value, response);
        if (command == L"todoSave") preferred = field(response, L"id");
        nextReminder = 0;
    } else if (command == L"timerCreate" || command == L"timerAction" || command == L"timerWorkflowEdit") {
        if (command == L"timerCreate") {
            if (!value.HasKey(L"countUp") && field(value, L"mode") == L"pomodoro")
                value.SetNamedValue(L"countUp", config.Lookup(L"FocusCountUp"));
            auto index = locate(tasks.todos.items, field(value, L"todoId"));
            if (field(value, L"name").empty() && index < tasks.todos.items.Size())
                value.SetNamedValue(L"name", tasks.todos.items.GetObjectAt(index).Lookup(L"title"));
        }
        focus.operate(command, value, response);
        if (command == L"timerCreate") {
            selected = L"timer:" + field(response, L"id");
            enabled = true;
            server.tier = 2;
        }
    } else if (command == L"workflowTemplateSave" || command == L"workflowTemplateDelete") {
        if (command == L"workflowTemplateDelete" && payload.ValueType() == JsonValueType::String)
            value.SetNamedValue(L"id", str(payload.GetString()));
        focus.changeTemplate(command, value, response);
    } else if (command == L"toggleVisibility") {
        enabled = !enabled;
        if (practice.active) advancePractice(enabled ? L"recover" : L"hide");
    } else if (command == L"expand") {
        enabled = true;
        server.tier = 2;
    } else if (command == L"collapse") {
        if (selected == L"clipboard") {
            selected.clear();
            server.tier = 0;
        } else {
            server.tier = 1;
        }
    } else if (command == L"practiceClickExpand")
        advancePractice(L"clickExpand");
    else if (command == L"practiceHoverExpand")
        advancePractice(L"hoverExpand");
    else if (command == L"practiceClickCollapse")
        advancePractice(L"clickCollapse");
    else if (command == L"practiceHoverCollapse")
        advancePractice(L"hoverCollapse");
    else if (command == L"gesturePractice") {
        auto id = field(value, L"id");
        auto act = field(value, L"action");
        require(!id.empty() && id.size() <= 64, L"教程会话无效");
        bool owns = practice.active && practice.owner == id;
        if (act == L"start") {
            if (owns) {
                response.SetNamedValue(L"practice", practice.state());
            } else {
                require(!practice.active && !server.locked, L"灵动岛正在处理其他操作，请稍后再试");
                bool hover = config.GetNamedBoolean(L"HoverExpand", false);
                bool click = config.GetNamedBoolean(L"ClickAnywhereExpand", true);
                bool swipe = config.GetNamedBoolean(L"SwipeActivities", true);
                std::vector<Text> st;
                if (hover || click) {
                    st.push_back(hover ? L"hoverExpand" : L"clickExpand");
                    st.push_back(hover ? L"hoverCollapse" : L"clickCollapse");
                }
                if (swipe) st.push_back(L"swipe");
                st.push_back(L"hide");
                st.push_back(L"recover");
                practice.active = true;
                practice.owner = id;
                practice.steps = std::move(st);
                practice.index = 0;
                practice.until = GetTickCount64() + 180000;
                practice.prevEnabled = enabled;
                practice.prevTier = server.tier.load();
                practice.prevSelected = selected;
                enabled = true;
                server.tier = 0;
                selected = L"practice:first";
                publish(false);
                response.SetNamedValue(L"practice", practice.state());
            }
        } else if (act == L"finish" || act == L"skip") {
            if (act == L"finish") require(owns && practice.index >= practice.steps.size(), L"请先完成当前实操步骤");
            if (!invalidSettings) {
                auto next = Object::Parse(config.Stringify());
                next.SetNamedValue(L"GesturePracticeSeen", flag(true));
                next.SetNamedValue(L"GestureTutorialSeen", flag(true));
                if (!directory.empty()) saveJson(directory / L"settings.json", next);
                config = next;
                markSettingsChanged();
            }
            if (owns) stopPractice();
        } else if (act == L"cancel") {
            if (owns) stopPractice();
        } else {
            require(false, L"教程操作无效");
        }
    } else if (command == L"islandSelect" || command == L"islandCycle") {
        publish();
        require(!components.empty(), L"无可用组件");
        if (command == L"islandSelect") {
            Text id(payload.GetString());
            require(std::ranges::find(components, id) != components.end(), L"组件不存在");
            selected = id;
        } else {
            auto index = std::ranges::find(components, selected) - components.begin();
            auto step = payload && payload.ValueType() == JsonValueType::Number && payload.GetNumber() == -1 ? -1 : 1;
            selected = components[(index + step + components.size()) % components.size()];
            if (practice.active) advancePractice(L"swipe");
        }
        enabled = true;
    } else if (command == L"update" || command == L"resetMotion" || command == L"resetAppearance" ||
               command == L"resetSettingsColors" || command == L"toggleNotifications" ||
               command == L"toggleAutoStart" || command == L"soundSelect" || command == L"resetBuiltinSounds") {
        const bool repaint = configure(command, value);
        refreshWidgetSources();
        if (!repaint) {
            refreshStateRevision();
            SetEvent(server.wake.get());
            return;
        }
    } else if (command == L"settings")
        showCenter(value);
    else if (command == L"settingsFocus")
        showCenter(Object::Parse(LR"({"page":"focus"})"));
    else if (command == L"settingsNotifications")
        showCenter(Object::Parse(LR"({"page":"notifications"})"));
    else if (command == L"settingsSystem")
        showCenter(Object::Parse(LR"({"page":"system"})"));
    else if (command == L"pageSeen") {
        if (value.GetNamedNumber(L"requestId", pendingId) == pendingId) {
            pendingPage.clear();
            pendingAction = nullptr;
        }
    } else if (command == L"pendingActionSeen") {
        pendingAction = nullptr;
    } else if (command == L"clearError") {
        error.clear();
    } else if (command == L"renderRetry") {
        renderFaulted = false;
        renderFaultReason.clear();
        renderFaultCount = 0;
        if (error.starts_with(L"灵动岛渲染已暂停")) error.clear();
        if (window) PostMessageW(window, Settings::renderReset, 0, 0);
        markStateChanged();
        publish(true);
        refreshStateRevision();
        response.SetNamedValue(L"retrying", flag(true));
        SetEvent(server.wake.get());
        return;
    } else if (command == L"dismissNotice") {
        noticeTimer.cancel();
        noticeKind.clear();
    } else if (command == L"synchronize") {
        refreshDisplays();
        const auto syncTick = GetTickCount64();
        resolveCenterFrontend(syncTick, true);
        resolveSettingsDark(syncTick, true);
        telemetry.requestImmediateMetrics();
        response.SetNamedValue(L"synchronized", flag(true));
    } else if (command == L"reloadSettings") {
        const bool reloaded = reloadSettingsFromDisk();
        require(reloaded, error.empty() ? L"重新加载 settings.json 失败" : error.c_str());
        publish(true);
        refreshStateRevision();
        response.SetNamedValue(L"reloaded", flag(true));
        snapshot(response);
    } else if (command == L"collectLogs") {
        Object diag;
        diag.SetNamedValue(L"version", str(L"5.6.3"));
        diag.SetNamedValue(L"processId", num(GetCurrentProcessId()));
        diag.SetNamedValue(L"dataDirectory", str(server.data));
        diag.SetNamedValue(L"displays", monitors);
        diag.SetNamedValue(L"taskbarMode", flag(config.GetNamedBoolean(L"TaskbarModeEnabled")));
        diag.SetNamedValue(L"lastError", error.empty() ? nil() : str(error));
        if (!directory.empty()) {
            auto out = directory / L"dotisle-diagnostics.json";
            try {
                saveJson(out, diag);
                response.SetNamedValue(L"path", str(out.wstring()));
            } catch (...) {}
        }
        response.SetNamedValue(L"diagnostics", diag);
        return;
    } else if (command == L"favorite") {
        auto live = server.live.load();
        auto title = live ? live->title : Text{};
        auto source = live ? live->source : Text{};
        bool invoke = !testPipe() && value.GetNamedBoolean(L"invoke", true);
        auto res = favoriteNeteaseTrack(title, source, invoke);
        response.SetNamedValue(L"success", flag(res.success));
        response.SetNamedValue(L"message", str(res.message));
        return;
    } else if (command == L"historyOpen") {
        auto id = field(value, L"id");
        if (id.empty() && payload && payload.ValueType() == JsonValueType::String) id = Text(payload.GetString());
        auto source = field(value, L"sourceId");
        if (source.empty() && !id.empty()) {
            for (auto item : notifications.history.items) {
                auto obj = item.GetObject();
                if (field(obj, L"id") == id) {
                    source = field(obj, L"sourceId");
                    if (source.empty()) source = field(obj, L"appId");
                    break;
                }
            }
        }
        if (!id.empty()) {
            notifications.markRead(id);
            publish(false);
            refreshStateRevision();
            SetEvent(server.wake.get());
        }
        require(!source.empty(), L"未找到可打开的来源应用");
        response.SetNamedValue(L"unreadCount", num(notifications.unreadCount()));
        if (testPipe()) {
            response.SetNamedValue(L"activated", flag(false));
            response.SetNamedValue(L"skippedForTest", flag(true));
        } else {
            response.SetNamedValue(L"activated", flag(activateApplication(source)));
        }
        return;
    } else if (command == L"notificationSourceIcon") {
        auto source = field(value, L"appId");
        if (source.empty()) source = field(value, L"sourceId");
        require(!source.empty(), L"缺少应用标识");
        auto png = testPipe() ? Text{} : extractAppIconPng(source, 32);
        response.SetNamedValue(L"png", str(png));
        response.SetNamedValue(L"available", flag(!png.empty()));
        return;
    } else if (command == L"extensionSetEnabled") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        require(value.HasKey(L"enabled") && value.Lookup(L"enabled").ValueType() == JsonValueType::Boolean,
                L"启用状态无效");
        bool on = value.GetNamedBoolean(L"enabled");
        auto extId = field(value, L"id");
        auto next = Object::Parse(config.Stringify());
        if (extId == L"mail") {
            next.SetNamedValue(L"MailExtensionEnabled", flag(on));
        } else if (extId == L"widgets") {
            next.SetNamedValue(L"WidgetSystemEnabled", flag(on));
        } else if (extId == L"quota") {
            auto q = next.GetNamedObject(L"AiQuotaMonitor", Object{});
            q.SetNamedValue(L"enabled", flag(on));
            next.SetNamedValue(L"AiQuotaMonitor", q);
        } else if (extId == L"hydration" || extId == L"sedentary") {
            auto rp = next.GetNamedObject(L"ReminderPlugins", Object{});
            auto item = rp.GetNamedObject(extId, Object{});
            item.SetNamedValue(L"enabled", flag(on));
            if (!item.HasKey(L"minutes")) item.SetNamedValue(L"minutes", num(extId == L"hydration" ? 60 : 45));
            rp.SetNamedValue(extId, item);
            next.SetNamedValue(L"ReminderPlugins", rp);
            response.SetNamedValue(L"reminderPlugins", rp);
        } else {
            throw L"扩展不存在";
        }
        if (!directory.empty()) saveJson(directory / L"settings.json", next);
        config = next;
        markSettingsChanged();
        if (extId == L"quota" && !testPipe()) {
            quotaMonitor.triggerRefresh(config.GetNamedObject(L"AiQuotaMonitor", Object{}),
                                        config.GetNamedArray(L"AiQuotaSources", Array{}), directory, true);
        }
        response.SetNamedValue(L"aiQuota", quotaMonitor.snapshot(config.GetNamedObject(L"AiQuotaMonitor", Object{}),
                                                                 config.GetNamedArray(L"AiQuotaSources", Array{}),
                                                                 testPipe() ? Path{} : directory));
        response.SetNamedValue(L"reminderPlugins", config.GetNamedObject(L"ReminderPlugins", Object{}));
    } else if (command == L"reminderPluginConfigure") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        auto extId = field(value, L"id");
        require(extId == L"hydration" || extId == L"sedentary", L"提醒扩展不存在");
        auto next = Object::Parse(config.Stringify());
        auto rp = next.GetNamedObject(L"ReminderPlugins", Object{});
        auto item = rp.GetNamedObject(extId, Object{});
        if (value.HasKey(L"enabled")) item.SetNamedValue(L"enabled", flag(value.GetNamedBoolean(L"enabled")));
        if (value.HasKey(L"minutes")) {
            double m = value.GetNamedNumber(L"minutes");
            require(m >= 1 && m <= 1440, L"提醒间隔须在 1 到 1440 分钟之间");
            item.SetNamedValue(L"minutes", num(m));
        }
        if (value.HasKey(L"goalMl")) {
            double g = std::clamp(value.GetNamedNumber(L"goalMl"), 200., 10000.);
            item.SetNamedValue(L"goalMl", num(g));
            item.SetNamedValue(L"dailyGoalMl", num(g));
        }
        if (value.HasKey(L"dailyGoalMl")) {
            double g = std::clamp(value.GetNamedNumber(L"dailyGoalMl"), 200., 10000.);
            item.SetNamedValue(L"goalMl", num(g));
            item.SetNamedValue(L"dailyGoalMl", num(g));
        }
        if (value.HasKey(L"servingMl"))
            item.SetNamedValue(L"servingMl", num(std::clamp(value.GetNamedNumber(L"servingMl"), 50., 2000.)));
        rp.SetNamedValue(extId, item);
        next.SetNamedValue(L"ReminderPlugins", rp);
        if (!directory.empty()) saveJson(directory / L"settings.json", next);
        config = next;
        markSettingsChanged();
        response.SetNamedValue(L"reminderPlugins", rp);
    } else if (command == L"widgetVolume") {
        desktopVolume.apply(static_cast<int>(integer(value, L"step", 5, 0, 10)) - 5,
                            value.GetNamedBoolean(L"mute", false));
        metrics.volumeLevel = desktopVolume.level;
        metrics.volumeMuted = desktopVolume.muted;
        telemetry.requestImmediateMetrics();
    } else if (command == L"hydrationRecord") {
        if (hydrationDate != tasks.today) {
            hydrationDate = tasks.today;
            hydrationDrankMl = 0;
        }
        int serving = 250;
        auto rp = config.GetNamedObject(L"ReminderPlugins", Object{});
        if (rp.HasKey(L"hydration"))
            serving = static_cast<int>(rp.GetNamedObject(L"hydration").GetNamedNumber(L"servingMl", 250.));
        auto saved = Object::Parse(config.Stringify());
        saved.SetNamedValue(L"WaterDate", str(tasks.today));
        saved.SetNamedValue(L"WaterMl", num(hydrationDrankMl + serving));
        require(!invalidSettings, L"设置文件异常");
        if (!directory.empty()) saveJson(directory / L"settings.json", saved);
        config = saved;
        markSettingsChanged();
        hydrationDrankMl += serving;
        Object hObj;
        hObj.SetNamedValue(L"drankMl", num(hydrationDrankMl));
        response.SetNamedValue(L"hydrationToday", hObj);
        response.SetNamedValue(L"message", str(L"已记录 " + std::to_wstring(serving) + L" mL"));
    } else if (command == L"aiQuotaConfigure" || command == L"aiQuotaRefresh" || command == L"aiQuotaSourceAdd" ||
               command == L"aiQuotaSourceRemove" || command == L"aiQuotaSourceTrigger") {
        std::wstring replyMsg = L"已更新 AI 额度状态";
        if (command == L"aiQuotaConfigure") {
            require(!invalidSettings, L"设置文件异常，原文件已保留");
            auto next = Object::Parse(config.Stringify());
            auto merged = next.GetNamedObject(L"AiQuotaMonitor", Object{});
            // 逐键合并，避免控制中心局部切换某个 Agent 开关时抹掉其余开关状态；敏感字段强制 DPAPI 加密，端点强制 SSRF 校验
            for (const auto& kv : value) {
                const std::wstring key(kv.Key());
                if (kv.Value() && kv.Value().ValueType() == JsonValueType::String) {
                    const std::wstring raw(kv.Value().GetString());
                    if (AiQuotaMonitor::isSensitiveFieldKey(key)) {
                        require(AiQuotaMonitor::isSafeHeaderValue(raw), L"凭据包含非法换行或控制字符");
                        if (!raw.empty() && !AiQuotaMonitor::isProtectedSecret(raw)) {
                            auto enc = AiQuotaMonitor::protectSecret(raw);
                            require(enc.has_value(), L"凭据 DPAPI 加密失败");
                            merged.SetNamedValue(key, str(*enc));
                            continue;
                        }
                    } else if (key == L"relayBaseUrl" || key == L"relayUrl" || key == L"endpoint" || key == L"site") {
                        if (!raw.empty()) {
                            thread_local std::wstring urlErr;
                            urlErr.clear();
                            require(AiQuotaMonitor::validateRelayUrl(raw, &urlErr),
                                    urlErr.empty() ? L"中转站地址无效" : urlErr.c_str());
                        }
                    }
                }
                merged.SetNamedValue(kv.Key(), kv.Value());
            }
            merged = AiQuotaMonitor::protectConfigSecrets(merged);
            next.SetNamedValue(L"AiQuotaMonitor", merged);
            next.SetNamedValue(L"AiQuotaSources",
                               AiQuotaMonitor::protectProfilesSecrets(next.GetNamedArray(L"AiQuotaSources", Array{})));
            if (!directory.empty()) saveJson(directory / L"settings.json", next);
            config = next;
            markSettingsChanged();
            if (!testPipe()) {
                quotaMonitor.triggerRefresh(config.GetNamedObject(L"AiQuotaMonitor", Object{}),
                                            config.GetNamedArray(L"AiQuotaSources", Array{}), directory, true);
            }
        } else if (command == L"aiQuotaRefresh") {
            if (!testPipe()) {
                quotaMonitor.triggerRefresh(config.GetNamedObject(L"AiQuotaMonitor", Object{}),
                                            config.GetNamedArray(L"AiQuotaSources", Array{}), directory, true);
            }
        } else if (command == L"aiQuotaSourceAdd") {
            require(!invalidSettings, L"设置文件异常，原文件已保留");
            thread_local std::wstring err;
            err.clear();
            require(AiQuotaMonitor::validateProfile(value, &err), err.empty() ? L"来源配置无效" : err.c_str());
            auto next = Object::Parse(config.Stringify());
            auto list = next.GetNamedArray(L"AiQuotaSources", Array{});
            auto id = field(value, L"id");
            Array updated;
            for (const auto& item : list) {
                if (item.ValueType() == JsonValueType::Object && field(item.GetObject(), L"id") != id)
                    updated.Append(item);
            }
            Object prof;
            prof.SetNamedValue(L"id", str(id));
            prof.SetNamedValue(L"provider", str(field(value, L"provider")));
            prof.SetNamedValue(L"site", str(field(value, L"site")));
            prof.SetNamedValue(L"name", str(field(value, L"name")));
            if (auto ag = field(value, L"agent"); !ag.empty()) prof.SetNamedValue(L"agent", str(ag));
            for (const auto& kv : value) {
                if (!kv.Value() || kv.Value().ValueType() != JsonValueType::String) continue;
                const std::wstring key(kv.Key());
                if (!AiQuotaMonitor::isSensitiveFieldKey(key)) continue;
                const std::wstring raw(kv.Value().GetString());
                if (raw.empty()) continue;
                auto enc = AiQuotaMonitor::protectSecret(raw);
                require(enc.has_value(), L"凭据 DPAPI 加密失败");
                prof.SetNamedValue(key, str(*enc));
            }
            updated.Append(prof);
            updated = AiQuotaMonitor::protectProfilesSecrets(updated);
            next.SetNamedValue(L"AiQuotaSources", updated);
            next.SetNamedValue(L"AiQuotaMonitor",
                               AiQuotaMonitor::protectConfigSecrets(next.GetNamedObject(L"AiQuotaMonitor", Object{})));
            if (!directory.empty()) saveJson(directory / L"settings.json", next);
            config = next;
            markSettingsChanged();
            if (!testPipe()) {
                quotaMonitor.triggerRefresh(config.GetNamedObject(L"AiQuotaMonitor", Object{}),
                                            config.GetNamedArray(L"AiQuotaSources", Array{}), directory, true);
            }
            replyMsg = L"已添加额度来源";
        } else if (command == L"aiQuotaSourceRemove") {
            require(!invalidSettings, L"设置文件异常，原文件已保留");
            auto id = field(value, L"id");
            requireTr(AiQuotaMonitor::isValidProfileId(id), "island.model.err.invalidSourceId", L"来源 ID 格式无效");
            auto next = Object::Parse(config.Stringify());
            auto list = next.GetNamedArray(L"AiQuotaSources", Array{});
            Array updated;
            for (const auto& item : list) {
                if (item.ValueType() == JsonValueType::Object && field(item.GetObject(), L"id") != id)
                    updated.Append(item);
            }
            next.SetNamedValue(L"AiQuotaSources", updated);
            if (!directory.empty()) saveJson(directory / L"settings.json", next);
            config = next;
            markSettingsChanged();
            quotaMonitor.removeSource(id, directory);
            replyMsg = L"已移除额度来源";
        } else if (command == L"aiQuotaSourceTrigger") {
            require(!invalidSettings, L"设置文件异常，原文件已保留");
            auto id = field(value, L"id");
            auto agent = field(value, L"agent");
            auto next = Object::Parse(config.Stringify());
            auto list = next.GetNamedArray(L"AiQuotaSources", Array{});
            Array updated;
            for (const auto& item : list) {
                if (item.ValueType() != JsonValueType::Object) continue;
                auto o = Object::Parse(item.GetObject().Stringify());
                if (field(o, L"id") == id) {
                    if (agent.empty())
                        o.Remove(L"agent");
                    else
                        o.SetNamedValue(L"agent", str(agent));
                }
                updated.Append(o);
            }
            updated = AiQuotaMonitor::protectProfilesSecrets(updated);
            next.SetNamedValue(L"AiQuotaSources", updated);
            if (!directory.empty()) saveJson(directory / L"settings.json", next);
            config = next;
            markSettingsChanged();
            replyMsg = L"余额检测方式已保存";
        }
        response.SetNamedValue(L"aiQuota", quotaMonitor.snapshot(config.GetNamedObject(L"AiQuotaMonitor", Object{}),
                                                                 config.GetNamedArray(L"AiQuotaSources", Array{}),
                                                                 testPipe() ? Path{} : directory));
        response.SetNamedValue(L"message", str(replyMsg));
    } else if (command == L"aiSessionConfigure" || command == L"aiSessionRefresh" || command == L"aiSessionReport" ||
               command == L"aiSessionRemove" || command == L"aiSessionAck" || command == L"aiSessionDismiss" ||
               command == L"aiSessionList" || command == L"aiSessionApprovalDecision" ||
               command == L"aiSessionFocusWindow") {
        std::wstring replyMsg = L"已更新 AI 会话状态";
        const auto nowUnixSec =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        const auto nowUnixMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        if (command == L"aiSessionConfigure") {
            require(!invalidSettings, L"设置文件异常，原文件已保留");
            auto next = Object::Parse(config.Stringify());
            auto merged = next.GetNamedObject(L"AiSessionMonitor", Object{});
            for (const auto& kv : value) {
                merged.SetNamedValue(kv.Key(), kv.Value());
            }
            next.SetNamedValue(L"AiSessionMonitor", merged);
            if (!directory.empty()) saveJson(directory / L"settings.json", next);
            config = next;
            loadAiSessionConfig();
            markSettingsChanged();
            pollAiSessions(GetTickCount64(), true);
            replyMsg = L"已保存 AI 会话追踪配置";
        } else if (command == L"aiSessionRefresh") {
            pollAiSessions(GetTickCount64(), true);
            replyMsg = L"已刷新 AI 会话状态";
        } else if (command == L"aiSessionReport") {
            auto parsed = ai_session::parseGenericSessionJson(wideToUtf8(std::wstring(value.Stringify())),
                                                              ai_session::SessionOrigin::Ipc, nowUnixSec);
            require(!parsed.empty(), L"会话上报缺少有效的 session id");
            for (auto& s : parsed) {
                aiSessions.upsert(std::move(s), nowUnixSec);
            }
            pollAiSessions(GetTickCount64(), false);
            markStateChanged();
            publish(false);
            SetEvent(server.wake.get());
            replyMsg = L"已接收 AI 会话上报";
        } else if (command == L"aiSessionRemove") {
            auto id = field(value, L"id");
            if (id.empty()) id = field(value, L"sessionId");
            require(!id.empty(), L"缺少会话 ID");
            aiSessions.remove(wideToUtf8(id));
            markStateChanged();
            publish(false);
            SetEvent(server.wake.get());
            replyMsg = L"已移除 AI 会话";
        } else if (command == L"aiSessionAck") {
            auto id = field(value, L"id");
            if (id.empty()) id = field(value, L"sessionId");
            if (id.empty() || id == L"*" || value.GetNamedBoolean(L"all", false)) {
                aiSessions.acknowledgeAll();
                replyMsg = L"已将全部 AI 会话标为已读";
            } else {
                aiSessions.acknowledge(wideToUtf8(id));
                replyMsg = L"已标记会话已读";
            }
            markStateChanged();
            publish(false);
            SetEvent(server.wake.get());
        } else if (command == L"aiSessionDismiss") {
            auto id = field(value, L"id");
            if (id.empty()) id = field(value, L"sessionId");
            require(!id.empty(), L"缺少会话 ID");
            aiSessions.dismiss(wideToUtf8(id));
            markStateChanged();
            publish(false);
            SetEvent(server.wake.get());
            replyMsg = L"已忽略该 AI 会话";
        } else if (command == L"aiSessionApprovalDecision") {
            auto sid = field(value, L"sessionId");
            if (sid.empty()) sid = field(value, L"id");
            require(!sid.empty(), L"缺少会话 ID");
            auto apprId = field(value, L"approvalId");
            auto decisionStr = field(value, L"decision");
            auto reason = field(value, L"reason");
            if (reason.empty()) reason = field(value, L"note");

            bool approved = false;
            if (!decisionStr.empty()) {
                if (decisionStr == L"approve" || decisionStr == L"approved" || decisionStr == L"allow") {
                    approved = true;
                } else if (decisionStr == L"reject" || decisionStr == L"rejected" || decisionStr == L"deny") {
                    approved = false;
                } else {
                    require(false, L"无效的审批决策，必须为 approve 或 reject");
                }
            } else if (value.HasKey(L"approved")) {
                approved = value.GetNamedBoolean(L"approved", false);
            } else {
                require(false, L"缺少审批决策字段 decision");
            }

            const auto res = aiSessions.submitApprovalDecisionDetailed(wideToUtf8(sid), wideToUtf8(apprId), approved,
                                                                       wideToUtf8(reason), nowUnixMs);
            require(res.success, utf8ToWide(res.error.empty() ? "审批决策提交失败" : res.error).c_str());
            replyMsg = approved ? L"已批准该 AI 会话审批请求" : L"已拒绝该 AI 会话审批请求";
            aiSessionFeedback = replyMsg;
            aiSessionFeedbackUntil = GetTickCount64() + 4500;
            response.SetNamedValue(L"sessionId", str(utf8ToWide(res.record.sessionId)));
            response.SetNamedValue(L"approvalId", str(utf8ToWide(res.record.approvalId)));
            response.SetNamedValue(L"decision", str(utf8ToWide(res.record.decision)));
            if (!res.decisionFilePath.empty()) {
                response.SetNamedValue(L"decisionFile", str(utf8ToWide(res.decisionFilePath)));
            }
            markStateChanged();
            publish(false);
            SetEvent(server.wake.get());
        } else if (command == L"aiSessionFocusWindow") {
            auto sid = field(value, L"sessionId");
            if (sid.empty()) sid = field(value, L"id");
            require(!sid.empty(), L"缺少会话 ID");
            const auto focusRes = aiSessions.requestFocusWindowDetailed(wideToUtf8(sid));
            const std::wstring matchedByW = utf8ToWide(ai_session::windowFocusMatchToString(focusRes.matchedBy));
            response.SetNamedValue(L"matchedBy", str(matchedByW));
            if (focusRes.focusedHwnd > 0)
                response.SetNamedValue(L"hwnd", num(static_cast<double>(focusRes.focusedHwnd)));
            if (focusRes.focusedPid > 0) response.SetNamedValue(L"pid", num(static_cast<double>(focusRes.focusedPid)));
            if (!focusRes.matchedTitle.empty()) {
                response.SetNamedValue(L"matchedTitle", str(utf8ToWide(focusRes.matchedTitle)));
            }
            if (!focusRes.success) {
                const std::wstring errW =
                    utf8ToWide(focusRes.error.empty() ? "未能激活目标终端或 IDE 窗口" : focusRes.error);
                aiSessionFeedback = errW;
                aiSessionFeedbackUntil = GetTickCount64() + 4500;
                response.SetNamedValue(L"success", flag(false));
                response.SetNamedValue(L"error", str(errW));
                response.SetNamedValue(L"message", str(errW));
                response.SetNamedValue(L"aiSessions", aiSessionSnapshot());
                markStateChanged();
                publish(false);
                SetEvent(server.wake.get());
                return;
            }
            replyMsg = L"已回跳至目标窗口 (" + matchedByW + L")";
            aiSessionFeedback = replyMsg;
            aiSessionFeedbackUntil = GetTickCount64() + 3500;
            markStateChanged();
            publish(false);
            SetEvent(server.wake.get());
        }
        response.SetNamedValue(L"aiSessions", aiSessionSnapshot());
        response.SetNamedValue(L"message", str(replyMsg));
    } else if (command == L"imAggregatorConfigure" || command == L"imAggregatorSnapshot" ||
               command == L"imAggregatorList" || command == L"imAggregatorIngest" ||
               command == L"imAggregatorMarkRead" || command == L"imAggregatorMarkAllRead" ||
               command == L"imAggregatorClearRead" || command == L"imAggregatorFocusWindow") {
        std::wstring replyMsg = L"已更新 IM 消息聚合状态";
        const auto nowUnixSec =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        if (command == L"imAggregatorConfigure") {
            require(!invalidSettings, L"设置文件异常，原文件已保留");
            auto next = Object::Parse(config.Stringify());
            auto merged = next.GetNamedObject(L"ImAggregator", Object{});
            for (const auto& kv : value) {
                merged.SetNamedValue(kv.Key(), kv.Value());
            }
            next.SetNamedValue(L"ImAggregator", merged);
            if (!directory.empty()) saveJson(directory / L"settings.json", next);
            config = next;
            loadImAggregatorConfig();
            markSettingsChanged();
            publish(false);
            SetEvent(server.wake.get());
            replyMsg = L"已保存 IM 消息聚合配置";
        } else if (command == L"imAggregatorIngest") {
            im_aggregator::ImMessageInput msg{};
            auto srcStr = field(value, L"source");
            if (!srcStr.empty()) msg.source = im_aggregator::sourceFromString(wideToUtf8(srcStr));
            msg.appId = wideToUtf8(field(value, L"appId"));
            msg.appName = wideToUtf8(field(value, L"appName"));
            msg.processName = wideToUtf8(field(value, L"processName"));
            msg.conversation = wideToUtf8(field(value, L"conversation"));
            msg.title = wideToUtf8(field(value, L"title"));
            msg.body = wideToUtf8(field(value, L"body"));
            msg.timestampSec = value.HasKey(L"timestampSec")
                                   ? static_cast<int64_t>(std::llround(value.GetNamedNumber(L"timestampSec", 0.0)))
                                   : nowUnixSec;
            if (value.HasKey(L"pid")) msg.pid = static_cast<uint32_t>(value.GetNamedNumber(L"pid", 0.0));
            if (value.HasKey(L"hwnd")) msg.hwnd = static_cast<uint64_t>(value.GetNamedNumber(L"hwnd", 0.0));
            const auto res = imAggregator.ingest(msg);
            response.SetNamedValue(L"accepted", flag(res.accepted));
            response.SetNamedValue(L"shouldPopup", flag(res.shouldPopup));
            response.SetNamedValue(L"mergedInBurst", flag(res.mergedInBurst));
            if (!res.conversationId.empty()) {
                response.SetNamedValue(L"conversationId", str(utf8ToWide(res.conversationId)));
            }
            markStateChanged();
            publish(false);
            SetEvent(server.wake.get());
            replyMsg = res.accepted ? L"已接收 IM 聚合消息" : L"IM 来源未启用或未识别";
        } else if (command == L"imAggregatorMarkRead") {
            auto cid = field(value, L"conversationId");
            if (cid.empty()) cid = field(value, L"id");
            require(!cid.empty(), L"缺少会话 ID");
            imAggregator.markConversationRead(wideToUtf8(cid));
            imFeedback = L"已标记该会话为已读";
            imFeedbackUntil = GetTickCount64() + 3000;
            markStateChanged();
            publish(false);
            SetEvent(server.wake.get());
            replyMsg = imFeedback;
        } else if (command == L"imAggregatorMarkAllRead") {
            imAggregator.markAllRead();
            imFeedback = L"已标记全部 IM 消息为已读";
            imFeedbackUntil = GetTickCount64() + 3000;
            markStateChanged();
            publish(false);
            SetEvent(server.wake.get());
            replyMsg = imFeedback;
        } else if (command == L"imAggregatorClearRead") {
            const size_t removed = imAggregator.clearRead();
            imFeedback =
                removed > 0 ? (L"已清理 " + std::to_wstring(removed) + L" 条已读会话") : L"暂无可清理的已读会话";
            imFeedbackUntil = GetTickCount64() + 3000;
            markStateChanged();
            publish(false);
            SetEvent(server.wake.get());
            replyMsg = imFeedback;
        } else if (command == L"imAggregatorFocusWindow") {
            auto cid = field(value, L"conversationId");
            if (cid.empty()) cid = field(value, L"id");
            auto srcStr = field(value, L"source");
            require(!cid.empty() || !srcStr.empty(), L"缺少会话 ID 或 IM 来源");
            const auto focusRes = !cid.empty()
                                      ? imAggregator.focusConversation(wideToUtf8(cid))
                                      : imAggregator.focusSource(im_aggregator::sourceFromString(wideToUtf8(srcStr)));
            const std::wstring matchedByW = utf8ToWide(ai_session::windowFocusMatchToString(focusRes.matchedBy));
            response.SetNamedValue(L"matchedBy", str(matchedByW));
            if (focusRes.focusedHwnd > 0)
                response.SetNamedValue(L"hwnd", num(static_cast<double>(focusRes.focusedHwnd)));
            if (focusRes.focusedPid > 0) response.SetNamedValue(L"pid", num(static_cast<double>(focusRes.focusedPid)));
            if (!focusRes.matchedTitle.empty()) {
                response.SetNamedValue(L"matchedTitle", str(utf8ToWide(focusRes.matchedTitle)));
            }
            if (!focusRes.success) {
                const std::wstring errW =
                    utf8ToWide(focusRes.error.empty() ? "未能激活目标 IM 窗口（应用可能未运行）" : focusRes.error);
                imFeedback = errW;
                imFeedbackUntil = GetTickCount64() + 4500;
                response.SetNamedValue(L"success", flag(false));
                response.SetNamedValue(L"error", str(errW));
                response.SetNamedValue(L"message", str(errW));
                response.SetNamedValue(L"imAggregator", imAggregatorSnapshot());
                markStateChanged();
                publish(false);
                SetEvent(server.wake.get());
                return;
            }
            replyMsg = L"已回跳至目标 IM 窗口 (" + matchedByW + L")";
            imFeedback = replyMsg;
            imFeedbackUntil = GetTickCount64() + 3500;
            markStateChanged();
            publish(false);
            SetEvent(server.wake.get());
        }
        response.SetNamedValue(L"imAggregator", imAggregatorSnapshot());
        response.SetNamedValue(L"message", str(replyMsg));
    } else if (command == L"mailOtp") {
        auto code = clean(field(value, L"code"), 16);
        auto sender = clean(field(value, L"from", L"邮箱验证码"), 80);
        if (!code.empty() && config.GetNamedBoolean(L"VerificationCodeEnabled") &&
            config.GetNamedBoolean(L"MailExtensionEnabled")) {
            notice = Activity{};
            notice.card = Card::notice;
            notice.title = sender;
            notice.value = code;
            notice.detail = L"邮箱验证码 · 点击复制";
            noticeKind = L"notice";
            noticeTimer.start(GetTickCount64(), 8000, timingConfig(),
                              server.alertPaused.load(std::memory_order_acquire));
            track(L"notice", notice);
        }
    } else if (command == L"widgetAdd" || command == L"widgetUpdate" || command == L"widgetRemove" ||
               command == L"widgetLaunch" || command == L"overviewWidgetSet" || command == L"overviewWidgetRemove") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        auto next = Object::Parse(config.Stringify());
        const bool overviewEdit = command == L"overviewWidgetSet" || command == L"overviewWidgetRemove";
        auto key = overviewEdit ? L"OverviewWidgets" : L"DesktopWidgets";
        auto list = next.GetNamedArray(key, Array{});
        if (command == L"widgetLaunch") {
            auto id = field(value, L"id");
            require(!id.empty(), L"组件 ID 无效");
            for (const auto& widgets : {list, next.GetNamedArray(L"OverviewWidgets", Array{})}) {
                auto index = locate(widgets, id);
                if (index == widgets.Size()) continue;
                auto item = widgets.GetObjectAt(index);
                require(field(item, L"kind") == L"launcher", L"该组件不支持启动");
                auto target = field(widgetOptions(item), L"target");
                const auto validated = island::widget_security::validateLauncherTarget(target);
                require(validated.kind != island::widget_security::TargetActionKind::Invalid, L"快捷入口目标无效");
                const wchar_t* verb = (validated.kind == island::widget_security::TargetActionKind::LocalDirectory)
                                          ? L"explore"
                                          : L"open";
                require(reinterpret_cast<INT_PTR>(ShellExecuteW(window, verb, validated.target.c_str(), nullptr,
                                                                nullptr, SW_SHOWNORMAL)) > 32,
                        L"无法打开快捷入口");
                return;
            }
            throw L"组件已移除";
        }
        if (overviewEdit) {
            const auto id = field(value, L"id"), kind = field(value, L"kind");
            require(!id.empty() || !kind.empty(), L"请指定组件 ID 或类型");
            if (command == L"overviewWidgetSet") require(!kind.empty(), L"请指定组件类型");
            Array remaining;
            Text existingID;
            for (auto raw : list) {
                auto item = raw.GetObject();
                bool match = !id.empty() ? field(item, L"id") == id : field(item, L"kind") == kind;
                if (match)
                    existingID = field(item, L"id");
                else
                    remaining.Append(item);
            }
            list = remaining;
            if (command == L"overviewWidgetSet") {
                Object item;
                item.SetNamedValue(L"kind", str(kind));
                item.SetNamedValue(L"id", str(!id.empty()           ? id
                                              : !existingID.empty() ? existingID
                                                                    : uniqueId(L"overview-")));
                item.SetNamedValue(L"config", value.GetNamedObject(L"config"));
                list.Append(item);
            }
        }
        if (command == L"widgetAdd") {
            require(list.Size() < 16, L"最多添加 16 个桌面组件");
            Object item = Object::Parse(value.Stringify());
            auto id = field(item, L"id");
            if (id.empty()) {
                id = uniqueId(L"w-");
                item.SetNamedValue(L"id", str(id));
            }
            if (!item.HasKey(L"hidden")) item.SetNamedValue(L"hidden", flag(false));
            list.Append(item);
            response.SetNamedValue(L"id", str(id));
        } else if (command == L"widgetUpdate") {
            auto id = field(value, L"id");
            require(!id.empty() && locate(list, id) < list.Size(), L"组件已移除");
            for (unsigned i = 0; i < list.Size(); ++i) {
                auto existing = list.GetObjectAt(i);
                if (field(existing, L"id") == id) {
                    for (auto pair : value) {
                        if (pair.Key() == L"configPatch") {
                            auto options = widgetOptions(existing);
                            for (auto change : pair.Value().GetObject())
                                options.SetNamedValue(change.Key(), change.Value());
                            existing.SetNamedValue(L"config", options);
                        } else
                            existing.SetNamedValue(pair.Key(), pair.Value());
                    }
                    existing.SetNamedValue(L"revision", num(existing.GetNamedNumber(L"revision", 0) + 1));
                    list.SetAt(i, existing);
                    break;
                }
            }
        } else if (command == L"widgetRemove") {
            auto id = field(value, L"id");
            if (id.empty() && payload && payload.ValueType() == JsonValueType::String) id = Text(payload.GetString());
            for (unsigned i = 0; i < list.Size(); ++i) {
                if (field(list.GetObjectAt(i), L"id") == id) {
                    list.RemoveAt(i);
                    break;
                }
            }
        }
        next.SetNamedValue(key, list);
        if (!directory.empty()) saveJson(directory / L"settings.json", next);
        config = next;
        refreshWidgetSources();
        markSettingsChanged();
        markWidgetsChanged();
        response.SetNamedValue(overviewEdit ? L"overviewWidgets" : L"desktopWidgets", list);
    } else if (command == L"neteaseEnableSilent") {
        const auto port = parseNeteaseCdpPort(field(config, L"NeteaseCdpPort", L"9223"));
        response.SetNamedValue(
            L"message",
            str(std::format(L"请使用 --remote-debugging-port={} 启动网易云音乐以启用精确进度同步与 CDP 元数据/封面/控制"
                            L"通道；未带参数启动时也会自动回退到窗口标题与原生/UIA 采集",
                            port)));
    } else if (command == L"wechatWarningConfirm" || command == L"wechatWarningCancel" ||
               command == L"wechatWarningOpen") {
        if (command == L"wechatWarningConfirm") {
            auto next = Object::Parse(config.Stringify());
            next.SetNamedValue(L"WeChatTaskbarWarningAccepted", flag(true));
            next.SetNamedValue(L"WeChatMessageHintsEnabled", flag(true));
            persistSettings(next);
            config = next;
            markSettingsChanged();
        }
    } else if (command == L"gesturePractice") {
        auto next = Object::Parse(config.Stringify());
        next.SetNamedValue(L"GesturePracticeSeen", flag(true));
        persistSettings(next);
        config = next;
        markSettingsChanged();
    } else if (command == L"updateChannel" || command == L"updateSource" || command == L"updateCheck" ||
               command == L"updateDownload" || command == L"updateCancel" || command == L"updateInstall" ||
               command == L"updateReview") {
        auto curCh = field(config, L"UpdateChannel", L"stable");
        auto curSrc = field(config, L"UpdateSource", i18n::defaultUpdateSource());
        if (command == L"updateChannel") {
            require(!invalidSettings, L"设置文件异常，原文件已保留");
            auto ch = payload && payload.ValueType() == JsonValueType::String ? Text(payload.GetString())
                                                                              : field(value, L"channel", L"stable");
            require(ch == L"stable" || ch == L"beta", L"无效更新渠道");
            auto next = Object::Parse(config.Stringify());
            next.SetNamedValue(L"UpdateChannel", str(ch));
            if (!directory.empty()) saveJson(directory / L"settings.json", next);
            config = next;
            markSettingsChanged();
            response.SetNamedValue(L"updateChannel", str(ch));
            response.SetNamedValue(L"message", str(ch == L"beta" ? L"已切换至测试版渠道" : L"已切换至正式版渠道"));
        } else if (command == L"updateSource") {
            require(!invalidSettings, L"设置文件异常，原文件已保留");
            auto src = payload && payload.ValueType() == JsonValueType::String ? Text(payload.GetString())
                                                                               : field(value, L"source", L"gitcode");
            require(src == L"gitcode" || src == L"gitee" || src == L"github", L"无效更新源");
            auto next = Object::Parse(config.Stringify());
            next.SetNamedValue(L"UpdateSource", str(src));
            if (!directory.empty()) saveJson(directory / L"settings.json", next);
            config = next;
            markSettingsChanged();
            response.SetNamedValue(L"updateSource", str(src));
            response.SetNamedValue(L"message", str(L"更新源已切换"));
        } else if (command == L"updateCheck") {
            updateChecked = true;
            updater.checkAsync(curCh, curSrc);
            response.SetNamedValue(L"softwareUpdate", updater.snapshot());
            response.SetNamedValue(L"message", str(L"正在检查更新…"));
        } else if (command == L"updateDownload") {
            updater.downloadAsync(curCh, curSrc);
            response.SetNamedValue(L"softwareUpdate", updater.snapshot());
            response.SetNamedValue(L"message", str(L"已开始下载更新"));
        } else if (command == L"updateCancel") {
            updater.cancel();
            response.SetNamedValue(L"softwareUpdate", updater.snapshot());
            response.SetNamedValue(L"message", str(L"已取消更新"));
        } else if (command == L"updateReview") {
            auto notes = updater.releaseNotesReply();
            response.SetNamedValue(L"version", notes.Lookup(L"version"));
            response.SetNamedValue(L"channel", notes.Lookup(L"channel"));
            response.SetNamedValue(L"source", notes.Lookup(L"source"));
            response.SetNamedValue(L"releaseNotes", notes.Lookup(L"releaseNotes"));
        } else if (command == L"updateInstall") {
            wchar_t selfPath[32768]{};
            GetModuleFileNameW(nullptr, selfPath, ARRAYSIZE(selfPath));
            std::wstring displayId = field(config, L"Display");
            if (window) {
                HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
                for (const auto& screen : displays()) {
                    if (screen.handle == monitor) {
                        displayId = screen.id;
                        break;
                    }
                }
            }
            std::wstring msg;
            bool started = updater.launchInstall(Path(selfPath).parent_path(), msg, displayId);
            response.SetNamedValue(L"softwareUpdate", updater.snapshot());
            response.SetNamedValue(L"message", str(msg));
            if (started && window) PostMessageW(window, WM_CLOSE, 0, 0);
        }
    } else if (command == L"weatherSetCity" || command == L"weatherLocate" || command == L"weatherRefresh") {
        auto city = clean(field(value, L"city"), 100);
        if (command == L"weatherSetCity") {
            require(!city.empty(), L"请输入城市名称");
            bool hasDigit = false, hasCjk = false, hasLetter = false;
            for (wchar_t ch : city) {
                if (ch >= L'0' && ch <= L'9')
                    hasDigit = true;
                else if (ch >= 0x4E00 && ch <= 0x9FFF)
                    hasCjk = true;
                else if ((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z'))
                    hasLetter = true;
            }
            require(!hasDigit && (hasCjk || hasLetter) && city.size() <= 32,
                    L"请输入有效的城市名称（不能包含数字或乱码）");
            auto next = Object::Parse(config.Stringify());
            next.SetNamedValue(L"WeatherCity", str(city));
            persistSettings(next);
            config = next;
            markSettingsChanged();
        } else if (!city.empty()) {
            auto next = Object::Parse(config.Stringify());
            next.SetNamedValue(L"WeatherCity", str(city));
            persistSettings(next);
            config = next;
            markSettingsChanged();
        }
        refreshWidgetSources();
        weather.select(weatherCity(), true);
        weather.poll(GetTickCount64());
        for (auto& [name, source] : otherCities) {
            source.select(name, true);
            source.poll(GetTickCount64());
        }
        response.SetNamedValue(L"city", str(weatherCity()));
    } else if (command == L"updatePersistent") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        Object po = (value.HasKey(L"persistent") && value.Lookup(L"persistent").ValueType() == JsonValueType::Object)
                        ? value.GetNamedObject(L"persistent")
                        : value;
        auto next = Object::Parse(config.Stringify());
        auto poClone = Object::Parse(po.Stringify());
        next.SetNamedValue(L"persistent", poClone);
        // 常驻模式与 IslandKeepVisibleEnabled 强联动，彻底杜绝顶部/侧边判定分裂
        const bool keepOn = field(poClone, L"mode", L"active_only") != L"active_only";
        next.SetNamedValue(L"IslandKeepVisibleEnabled", flag(keepOn));
        if (!directory.empty()) saveJson(directory / L"settings.json", next);
        config = next;
        markSettingsChanged();
        response.SetNamedValue(L"message", str(L"常驻模式配置已保存"));
    } else if (command == L"toggleMicMute") {
        SystemMetrics mic;
        if (mic.toggleMicMute()) metrics.micMuted = mic.micMuted;
        telemetry.requestImmediateMetrics();
        response.SetNamedValue(L"micMuted", flag(metrics.micMuted));
    } else if (command == L"shelfAdd") {
        std::vector<std::wstring> paths;
        if (value.HasKey(L"paths") && value.Lookup(L"paths").ValueType() == JsonValueType::Array) {
            auto arr = value.GetNamedArray(L"paths");
            for (unsigned i = 0; i < arr.Size(); ++i) {
                if (arr.GetAt(i).ValueType() == JsonValueType::String) {
                    auto p = Text(arr.GetStringAt(i));
                    if (!p.empty()) paths.push_back(std::move(p));
                }
            }
        }
        if (auto single = field(value, L"path"); !single.empty()) {
            paths.push_back(std::move(single));
        }
        require(!paths.empty(), L"请提供至少一个有效文件路径");
        auto targetFolder = field(value, L"targetFolder");
        auto action = shelf::dropActionFromString(field(value, L"dropAction", L"stage"));
        if (!targetFolder.empty() && action != shelf::DropAction::Stage && !testPipe()) {
            startShelfTransfer(paths, targetFolder, action);
        } else {
            shelfStore.addPaths(paths, !testPipe());
            shelfStore.setTransferStatus({});
        }
        if (value.GetNamedBoolean(L"activate", false)) {
            selected = L"shelf";
            enabled = true;
            server.tier = 2;
        }
        if (shelfStore.config().persistOnExit) saveShelf();
        response.SetNamedValue(L"shelf", shelfSnapshot());
    } else if (command == L"shelfRemove") {
        auto id = field(value, L"id");
        auto path = field(value, L"path");
        bool removed = false;
        if (!id.empty())
            removed = shelfStore.removeById(id);
        else if (!path.empty())
            removed = shelfStore.removeByPath(path);
        else
            require(false, L"请提供要移除的暂存项 ID 或路径");
        require(removed, L"未找到指定的暂存项");
        if (shelfStore.empty() && selected == L"shelf" && !shelfDragActive) {
            selected = shelfPrevSelected.empty() ? L"music" : shelfPrevSelected;
        }
        if (shelfStore.config().persistOnExit) saveShelf();
        response.SetNamedValue(L"shelf", shelfSnapshot());
    } else if (command == L"shelfClear") {
        shelfStore.clear();
        shelfStore.setTransferStatus({});
        if (selected == L"shelf" && !shelfDragActive) {
            selected = shelfPrevSelected.empty() ? L"music" : shelfPrevSelected;
        }
        if (shelfStore.config().persistOnExit) saveShelf();
        response.SetNamedValue(L"shelf", shelfSnapshot());
    } else if (command == L"shelfSetMode") {
        auto modeStr =
            payload && payload.ValueType() == JsonValueType::String ? Text(payload.GetString()) : field(value, L"mode");
        if (!modeStr.empty()) {
            require(modeStr == L"copy" || modeStr == L"move" || modeStr == L"Copy" || modeStr == L"Move",
                    L"传输模式仅支持 copy 或 move");
            shelfStore.setMode(shelf::modeFromString(modeStr));
        }
        if (value.HasKey(L"maxItems") && value.Lookup(L"maxItems").ValueType() == JsonValueType::Number) {
            double lim = value.GetNamedNumber(L"maxItems");
            require(lim >= static_cast<double>(shelf::kMinMaxItems) && lim <= static_cast<double>(shelf::kMaxMaxItems),
                    L"暂存上限范围为 1-100");
            shelfStore.setMaxItems(static_cast<size_t>(lim));
        }
        if (value.HasKey(L"persist") && value.Lookup(L"persist").ValueType() == JsonValueType::Boolean) {
            shelfStore.setPersistOnExit(value.GetNamedBoolean(L"persist"));
        }
        if (!invalidSettings) {
            auto next = Object::Parse(config.Stringify());
            next.SetNamedValue(L"FileShelf", serializeFileShelfConfig(shelfStore.config()));
            if (!directory.empty()) saveJson(directory / L"settings.json", next);
            config = next;
            centerSettings = nullptr;
        }
        if (shelfStore.config().persistOnExit) saveShelf();
        response.SetNamedValue(L"shelf", shelfSnapshot());
    } else if (command == L"clipboardClearUnpinned") {
        auto cleared = clipboard.clearUnpinned();
        response.SetNamedValue(L"cleared", num(static_cast<double>(cleared)));
    } else if (command == L"clipboardTogglePause") {
        auto next = Object::Parse(config.Stringify());
        bool paused = !config.GetNamedBoolean(L"ClipboardPaused", false);
        next.SetNamedValue(L"ClipboardPaused", flag(paused));
        persistSettings(next);
        config = next;
        centerSettings = nullptr;
        applyClipboardPolicy();
        response.SetNamedValue(L"paused", flag(paused));
    } else if (command == L"clipboardPin") {
        auto id = field(value, L"id");
        require(!id.empty() && clipboard.togglePin(id), L"剪贴板条目不存在或置顶数量已满");
        dirtyClipboardPins = true;
        saveClipboardPins();
    } else if (command == L"clipboardDelete") {
        auto id = field(value, L"id");
        auto existing = clipboard.find(id);
        require(existing.has_value() && clipboard.remove(id), L"剪贴板条目不存在");
        if (existing->pinned) {
            dirtyClipboardPins = true;
            saveClipboardPins();
        }
    } else if (command == L"clipboardCopy") {
        auto id = field(value, L"id");
        auto existing = clipboard.find(id);
        require(existing.has_value(), L"剪贴板条目不存在");
        if (!existing->isRestorable()) {
            clipboardFeedback = i18n::tr("island.card.clipboard.err.unavailable", L"图片原数据不可用，无法复制");
            clipboardFeedbackUntil = GetTickCount64() + 4000;
            publish(false);
            SetEvent(server.wake.get());
            require(false, L"图片原数据不可用，无法复制");
        }
        clipboardFeedback.clear();
        clipboardFeedbackUntil = 0;
        auto copy = std::make_shared<ClipboardEntry>(*existing);
        server.clipboardPendingWrite.store(std::move(copy));
        server.clipboardPendingAutoPaste.store(value.GetNamedBoolean(L"autoPaste", false));
        PostMessageW(window, Settings::clipboardWrite, 0, 0);
    } else if (command == L"clipboardSummon") {
        if (config.GetNamedBoolean(L"ClipboardEnabled", true)) {
            selected = L"clipboard";
            enabled = true;
            server.tier = 2;
            publish(true);
            PostMessageW(window, Settings::clipboardSummon, 0, 0);
        }
    } else if (command == L"getClipboardState") {
        auto query = field(value, L"query");
        response.SetNamedValue(L"clipboard", clipboardSnapshot(query));
    } else if (command == L"setClipboardConfig") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        auto next = Object::Parse(config.Stringify());
        if (value.HasKey(L"enabled") && value.Lookup(L"enabled").ValueType() == JsonValueType::Boolean)
            next.SetNamedValue(L"ClipboardEnabled", flag(value.GetNamedBoolean(L"enabled")));
        if (value.HasKey(L"paused") && value.Lookup(L"paused").ValueType() == JsonValueType::Boolean)
            next.SetNamedValue(L"ClipboardPaused", flag(value.GetNamedBoolean(L"paused")));
        if (value.HasKey(L"autoPaste") && value.Lookup(L"autoPaste").ValueType() == JsonValueType::Boolean)
            next.SetNamedValue(L"ClipboardAutoPaste", flag(value.GetNamedBoolean(L"autoPaste")));
        if (value.HasKey(L"ignoreSensitive") && value.Lookup(L"ignoreSensitive").ValueType() == JsonValueType::Boolean)
            next.SetNamedValue(L"ClipboardIgnoreSensitive", flag(value.GetNamedBoolean(L"ignoreSensitive")));
        if (value.HasKey(L"historyLimit") && value.Lookup(L"historyLimit").ValueType() == JsonValueType::Number) {
            const double lim = std::clamp(value.GetNamedNumber(L"historyLimit"), 10., 200.);
            next.SetNamedValue(L"ClipboardHistoryLimit", num(lim));
        }
        if (value.HasKey(L"excludedApps") && value.Lookup(L"excludedApps").ValueType() == JsonValueType::Array) {
            Array apps;
            for (auto entry : value.GetNamedArray(L"excludedApps")) {
                if (entry.ValueType() == JsonValueType::String) {
                    Text app(entry.GetString());
                    if (!app.empty()) apps.Append(str(app));
                }
            }
            next.SetNamedValue(L"ClipboardExcludedApps", apps);
        }
        if (value.HasKey(L"hotkey") && value.Lookup(L"hotkey").ValueType() == JsonValueType::String) {
            Text hk(value.GetNamedString(L"hotkey", L""));
            next.SetNamedValue(L"ClipboardHotkey", str(hk));
            if (server.media && !testPipe()) {
                try {
                    binding.change(HotkeySlot::clipboard, Shortcut::parse(hk));
                    clipboardHotkeyError.clear();
                } catch (const wchar_t* message) {
                    clipboardHotkeyError = message;
                }
            }
        }
        if (!directory.empty()) saveJson(directory / L"settings.json", next);
        config = next;
        applyClipboardPolicy();
        markSettingsChanged();
        response.SetNamedValue(L"clipboard", clipboardSnapshot());
    } else if (command == L"pinClipboardItem") {
        auto id = field(value, L"id");
        require(!id.empty(), L"缺少剪贴板条目 ID");
        bool ok = false;
        if (value.HasKey(L"pinned") && value.Lookup(L"pinned").ValueType() == JsonValueType::Boolean) {
            ok = clipboard.setPinned(id, value.GetNamedBoolean(L"pinned"));
        } else {
            ok = clipboard.togglePin(id);
        }
        require(ok, L"剪贴板条目不存在或置顶数量已满");
        dirtyClipboardPins = true;
        saveClipboardPins();
        response.SetNamedValue(L"clipboard", clipboardSnapshot());
    } else if (command == L"deleteClipboardItem") {
        auto id = field(value, L"id");
        auto existing = clipboard.find(id);
        require(existing.has_value() && clipboard.remove(id), L"剪贴板条目不存在");
        if (existing->pinned) {
            dirtyClipboardPins = true;
            saveClipboardPins();
        }
        response.SetNamedValue(L"clipboard", clipboardSnapshot());
    } else if (command == L"clearClipboardHistory") {
        const bool includePinned = value.GetNamedBoolean(L"includePinned", false);
        size_t cleared = 0;
        if (includePinned) {
            cleared = clipboard.totalCount();
            clipboard.clearAll();
            dirtyClipboardPins = true;
            saveClipboardPins();
        } else {
            cleared = clipboard.clearUnpinned();
        }
        response.SetNamedValue(L"cleared", num(static_cast<double>(cleared)));
        response.SetNamedValue(L"clipboard", clipboardSnapshot());
    } else if (command == L"pasteClipboardItem") {
        auto id = field(value, L"id");
        auto existing = clipboard.find(id);
        require(existing.has_value(), L"剪贴板条目不存在");
        if (!existing->isRestorable()) {
            clipboardFeedback = i18n::tr("island.card.clipboard.err.unavailable", L"图片原数据不可用，无法复制");
            clipboardFeedbackUntil = GetTickCount64() + 4000;
            publish(false);
            SetEvent(server.wake.get());
            require(false, L"图片原数据不可用，无法复制");
        }
        clipboardFeedback.clear();
        clipboardFeedbackUntil = 0;
        auto copy = std::make_shared<ClipboardEntry>(*existing);
        server.clipboardPendingWrite.store(std::move(copy));
        server.clipboardPendingAutoPaste.store(value.GetNamedBoolean(L"autoPaste", true));
        PostMessageW(window, Settings::clipboardWrite, 0, 0);
        response.SetNamedValue(L"clipboard", clipboardSnapshot());
    } else if (command == L"getShelfState") {
        response.SetNamedValue(L"shelf", shelfSnapshot());
    } else if (command == L"setShelfConfig") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        shelf::ShelfConfig nextCfg = shelfStore.config();
        if (value.HasKey(L"enabled") && value.Lookup(L"enabled").ValueType() == JsonValueType::Boolean)
            nextCfg.enabled = value.GetNamedBoolean(L"enabled");
        if (value.HasKey(L"autoExpandOnDrag") &&
            value.Lookup(L"autoExpandOnDrag").ValueType() == JsonValueType::Boolean)
            nextCfg.autoExpandOnDrag = value.GetNamedBoolean(L"autoExpandOnDrag");
        if (auto modeStr = field(value, L"mode"); !modeStr.empty()) {
            nextCfg.mode = shelf::modeFromString(modeStr, nextCfg.mode);
        } else if (auto legacyModeStr = field(value, L"transferMode"); !legacyModeStr.empty()) {
            nextCfg.mode = shelf::modeFromString(legacyModeStr, nextCfg.mode);
        }
        if (value.HasKey(L"maxItems") && value.Lookup(L"maxItems").ValueType() == JsonValueType::Number) {
            nextCfg.maxItems = static_cast<size_t>(std::clamp(value.GetNamedNumber(L"maxItems"),
                                                              static_cast<double>(shelf::kMinMaxItems),
                                                              static_cast<double>(shelf::kMaxMaxItems)));
        }
        if (value.HasKey(L"ttlMinutes") && value.Lookup(L"ttlMinutes").ValueType() == JsonValueType::Number) {
            nextCfg.ttlMinutes = static_cast<uint32_t>(
                std::clamp(value.GetNamedNumber(L"ttlMinutes"), 0., static_cast<double>(shelf::kMaxTtlMinutes)));
        } else if (value.HasKey(L"autoExpireMinutes") &&
                   value.Lookup(L"autoExpireMinutes").ValueType() == JsonValueType::Number) {
            nextCfg.ttlMinutes = static_cast<uint32_t>(
                std::clamp(value.GetNamedNumber(L"autoExpireMinutes"), 0., static_cast<double>(shelf::kMaxTtlMinutes)));
        }
        if (value.HasKey(L"clearOnExit") && value.Lookup(L"clearOnExit").ValueType() == JsonValueType::Boolean) {
            nextCfg.clearOnExit = value.GetNamedBoolean(L"clearOnExit");
            nextCfg.persistOnExit = !nextCfg.clearOnExit;
        } else if (value.HasKey(L"persist") && value.Lookup(L"persist").ValueType() == JsonValueType::Boolean) {
            nextCfg.persistOnExit = value.GetNamedBoolean(L"persist");
            nextCfg.clearOnExit = !nextCfg.persistOnExit;
        }
        if (value.HasKey(L"showPreviewBadge") &&
            value.Lookup(L"showPreviewBadge").ValueType() == JsonValueType::Boolean)
            nextCfg.showPreviewBadge = value.GetNamedBoolean(L"showPreviewBadge");
        shelfStore.setConfig(nextCfg);
        auto next = Object::Parse(config.Stringify());
        next.SetNamedValue(L"FileShelf", serializeFileShelfConfig(shelfStore.config()));
        if (!directory.empty()) saveJson(directory / L"settings.json", next);
        config = next;
        markSettingsChanged();
        if (shelfStore.config().persistOnExit) saveShelf();
        response.SetNamedValue(L"shelf", shelfSnapshot());
    } else if (command == L"shelfOpenFolder") {
        auto id = field(value, L"id");
        const auto* item = shelfStore.findById(id);
        require(item != nullptr, L"未找到指定的暂存项");
        if (!testPipe()) {
            const std::wstring arg = L"/select,\"" + item->path + L"\"";
            ShellExecuteW(window, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
        }
        response.SetNamedValue(L"path", str(item->path));
        response.SetNamedValue(L"shelf", shelfSnapshot());
    } else if (command == L"shelfCopyPaths") {
        auto id = field(value, L"id");
        auto paths = shelfStore.copyPaths(id);
        require(!paths.empty(), L"当前没有可复制的有效文件路径");
        if (!testPipe()) {
            auto copy = std::make_shared<ClipboardEntry>();
            copy->kind = ClipboardKind::files;
            copy->files = paths;
            server.clipboardPendingWrite.store(std::move(copy));
            server.clipboardPendingAutoPaste.store(false);
            PostMessageW(window, Settings::clipboardWrite, 0, 0);
        }
        Array copiedArr;
        for (const auto& p : paths)
            copiedArr.Append(str(p));
        response.SetNamedValue(L"copiedPaths", copiedArr);
        response.SetNamedValue(L"shelf", shelfSnapshot());
    } else if (command == L"getUnreadInboxState") {
        unreadInbox.syncFromImAggregator(imAggregator);
        const auto filter = unread_inbox::sourceFromString(wideToUtf8(field(value, L"source", L"all")));
        response.SetNamedValue(L"unreadInbox", unreadInboxSnapshot(filter));
    } else if (command == L"setUnreadInboxConfig") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        unread_inbox::UnreadInboxConfig nextCfg = unreadInbox.config();
        if (value.HasKey(L"enabled") && value.Lookup(L"enabled").ValueType() == JsonValueType::Boolean)
            nextCfg.enabled = value.GetNamedBoolean(L"enabled");
        if (value.HasKey(L"maxItems") && value.Lookup(L"maxItems").ValueType() == JsonValueType::Number)
            nextCfg.maxItems = static_cast<size_t>(std::clamp(
                value.GetNamedNumber(L"maxItems"), static_cast<double>(unread_inbox::UnreadInboxConfig::kMinMaxItems),
                static_cast<double>(unread_inbox::UnreadInboxConfig::kMaxMaxItems)));
        if (value.HasKey(L"autoMarkReadOnClick") &&
            value.Lookup(L"autoMarkReadOnClick").ValueType() == JsonValueType::Boolean)
            nextCfg.autoMarkReadOnClick = value.GetNamedBoolean(L"autoMarkReadOnClick");
        if (value.HasKey(L"includeIm") && value.Lookup(L"includeIm").ValueType() == JsonValueType::Boolean)
            nextCfg.includeIm = value.GetNamedBoolean(L"includeIm");
        if (value.HasKey(L"includeSystem") && value.Lookup(L"includeSystem").ValueType() == JsonValueType::Boolean)
            nextCfg.includeSystem = value.GetNamedBoolean(L"includeSystem");
        if (value.HasKey(L"includeMail") && value.Lookup(L"includeMail").ValueType() == JsonValueType::Boolean)
            nextCfg.includeMail = value.GetNamedBoolean(L"includeMail");
        if (value.HasKey(L"includePlugin") && value.Lookup(L"includePlugin").ValueType() == JsonValueType::Boolean)
            nextCfg.includePlugin = value.GetNamedBoolean(L"includePlugin");
        if (value.HasKey(L"collectDuringDnd") &&
            value.Lookup(L"collectDuringDnd").ValueType() == JsonValueType::Boolean)
            nextCfg.collectDuringDnd = value.GetNamedBoolean(L"collectDuringDnd");
        if (value.HasKey(L"mutedSources") && value.Lookup(L"mutedSources").ValueType() == JsonValueType::Array) {
            nextCfg.mutedSources.clear();
            for (auto entry : value.GetNamedArray(L"mutedSources")) {
                if (entry.ValueType() == JsonValueType::String) {
                    std::string s = wideToUtf8(Text(entry.GetString()));
                    if (!s.empty()) nextCfg.mutedSources.push_back(std::move(s));
                }
            }
        }
        nextCfg.clamp();
        unreadInbox.setConfig(nextCfg);
        auto next = Object::Parse(config.Stringify());
        Object icfg;
        icfg.SetNamedValue(L"enabled", flag(nextCfg.enabled));
        icfg.SetNamedValue(L"maxItems", num(static_cast<double>(nextCfg.maxItems)));
        icfg.SetNamedValue(L"autoMarkReadOnClick", flag(nextCfg.autoMarkReadOnClick));
        icfg.SetNamedValue(L"includeIm", flag(nextCfg.includeIm));
        icfg.SetNamedValue(L"includeSystem", flag(nextCfg.includeSystem));
        icfg.SetNamedValue(L"includeMail", flag(nextCfg.includeMail));
        icfg.SetNamedValue(L"includePlugin", flag(nextCfg.includePlugin));
        icfg.SetNamedValue(L"collectDuringDnd", flag(nextCfg.collectDuringDnd));
        Array mutedArr;
        for (const auto& m : nextCfg.mutedSources)
            mutedArr.Append(str(utf8ToWide(m)));
        icfg.SetNamedValue(L"mutedSources", mutedArr);
        next.SetNamedValue(L"UnreadInbox", icfg);
        if (!directory.empty()) saveJson(directory / L"settings.json", next);
        config = next;
        markSettingsChanged();
        response.SetNamedValue(L"unreadInbox", unreadInboxSnapshot());
    } else if (command == L"inboxMarkRead") {
        auto id = field(value, L"id");
        require(!id.empty(), L"缺少收件箱条目 ID");
        unreadInbox.markRead(wideToUtf8(id), &imAggregator);
        markStateChanged();
        response.SetNamedValue(L"unreadInbox", unreadInboxSnapshot());
        response.SetNamedValue(L"imAggregator", imAggregatorSnapshot());
    } else if (command == L"inboxMarkSourceRead") {
        const auto src = unread_inbox::sourceFromString(wideToUtf8(field(value, L"source", L"all")));
        unreadInbox.markSourceRead(src, &imAggregator);
        if (src == unread_inbox::InboxSource::All || src == unread_inbox::InboxSource::System) {
            notifications.markAllRead();
        }
        markStateChanged();
        response.SetNamedValue(L"unreadInbox", unreadInboxSnapshot());
        response.SetNamedValue(L"imAggregator", imAggregatorSnapshot());
    } else if (command == L"inboxMarkAllRead") {
        unreadInbox.markAllRead(&imAggregator);
        notifications.markAllRead();
        markStateChanged();
        response.SetNamedValue(L"unreadInbox", unreadInboxSnapshot());
        response.SetNamedValue(L"imAggregator", imAggregatorSnapshot());
    } else if (command == L"inboxClearRead") {
        const size_t cleared = unreadInbox.clearRead();
        markStateChanged();
        response.SetNamedValue(L"cleared", num(static_cast<double>(cleared)));
        response.SetNamedValue(L"unreadInbox", unreadInboxSnapshot());
    } else if (command == L"inboxClearAll") {
        const size_t cleared = unreadInbox.clearAll(&imAggregator);
        notifications.clear(L"");
        markStateChanged();
        response.SetNamedValue(L"cleared", num(static_cast<double>(cleared)));
        response.SetNamedValue(L"unreadInbox", unreadInboxSnapshot());
    } else if (command == L"getCalendarState") {
        response.SetNamedValue(L"calendarSync", calendarSyncSnapshot());
    } else if (command == L"setCalendarConfig") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        calendar_sync::CalendarSyncConfig nextCfg = calendarSync.config();
        if (value.HasKey(L"enabled") && value.Lookup(L"enabled").ValueType() == JsonValueType::Boolean)
            nextCfg.enabled = value.GetNamedBoolean(L"enabled");
        if (value.HasKey(L"reminderLeadMinutes") &&
            value.Lookup(L"reminderLeadMinutes").ValueType() == JsonValueType::Number)
            nextCfg.reminderLeadMinutes = static_cast<int>(std::lround(value.GetNamedNumber(L"reminderLeadMinutes")));
        if (value.HasKey(L"syncIntervalMinutes") &&
            value.Lookup(L"syncIntervalMinutes").ValueType() == JsonValueType::Number)
            nextCfg.syncIntervalMinutes = static_cast<int>(std::lround(value.GetNamedNumber(L"syncIntervalMinutes")));
        if (value.HasKey(L"todayOnly") && value.Lookup(L"todayOnly").ValueType() == JsonValueType::Boolean)
            nextCfg.todayOnly = value.GetNamedBoolean(L"todayOnly");
        if (value.HasKey(L"showTodos") && value.Lookup(L"showTodos").ValueType() == JsonValueType::Boolean)
            nextCfg.showTodos = value.GetNamedBoolean(L"showTodos");
        if (value.HasKey(L"oneClickJoinEnabled") &&
            value.Lookup(L"oneClickJoinEnabled").ValueType() == JsonValueType::Boolean)
            nextCfg.oneClickJoinEnabled = value.GetNamedBoolean(L"oneClickJoinEnabled");
        nextCfg.clamp();
        calendarSync.setConfig(nextCfg);
        auto next = Object::Parse(config.Stringify());
        saveCalendarSyncConfigToObject(next);
        if (!directory.empty()) saveJson(directory / L"settings.json", next);
        config = next;
        markSettingsChanged();
        publish(false);
        response.SetNamedValue(L"calendarSync", calendarSyncSnapshot());
    } else if (command == L"addCalendarSource") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        calendar_sync::CalendarSource src;
        src.id = wideToUtf8(field(value, L"id"));
        src.name = wideToUtf8(field(value, L"name"));
        src.type = calendar_sync::sourceTypeFromString(wideToUtf8(field(value, L"type", L"IcsUrl")));
        src.url = wideToUtf8(field(value, L"url"));
        src.enabled = value.GetNamedBoolean(L"enabled", true);
        src.colorHex = wideToUtf8(field(value, L"colorHex", L"#2563EB"));
        src.refreshIntervalMinutes =
            static_cast<int>(std::lround(value.GetNamedNumber(L"refreshIntervalMinutes", 30.0)));
        src.username = wideToUtf8(field(value, L"username"));
        src.credentialRef = wideToUtf8(field(value, L"credentialRef"));
        std::string errMsg;
        const bool added = calendarSync.addOrUpdateSource(std::move(src), &errMsg);
        const std::wstring wErr = utf8ToWide(errMsg.empty() ? "无效的日历订阅源" : errMsg);
        require(added, wErr.c_str());
        auto next = Object::Parse(config.Stringify());
        saveCalendarSyncConfigToObject(next);
        if (!directory.empty()) saveJson(directory / L"settings.json", next);
        config = next;
        markSettingsChanged();
        startCalendarSyncAsync(server.media && !testPipe());
        response.SetNamedValue(L"calendarSync", calendarSyncSnapshot());
    } else if (command == L"removeCalendarSource") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        const auto id = wideToUtf8(field(value, L"id"));
        require(!id.empty(), L"缺少日历订阅源 ID");
        calendarSync.removeSource(id);
        auto next = Object::Parse(config.Stringify());
        saveCalendarSyncConfigToObject(next);
        if (!directory.empty()) saveJson(directory / L"settings.json", next);
        config = next;
        markSettingsChanged();
        publish(false);
        response.SetNamedValue(L"calendarSync", calendarSyncSnapshot());
    } else if (command == L"setCalendarSourceEnabled") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        const auto id = wideToUtf8(field(value, L"id"));
        require(!id.empty(), L"缺少日历订阅源 ID");
        const bool en = value.GetNamedBoolean(L"enabled", true);
        require(calendarSync.setSourceEnabled(id, en), L"未找到指定的日历订阅源");
        auto next = Object::Parse(config.Stringify());
        saveCalendarSyncConfigToObject(next);
        if (!directory.empty()) saveJson(directory / L"settings.json", next);
        config = next;
        markSettingsChanged();
        publish(false);
        response.SetNamedValue(L"calendarSync", calendarSyncSnapshot());
    } else if (command == L"syncCalendarNow") {
        startCalendarSyncAsync(server.media && !testPipe());
        response.SetNamedValue(L"calendarSync", calendarSyncSnapshot());
    } else if (command == L"dismissCalendarReminder") {
        const auto eventKey = wideToUtf8(field(value, L"eventId", field(value, L"occurrenceId", field(value, L"uid"))));
        require(!eventKey.empty(), L"缺少日程提醒标识");
        const int64_t snoozeSec = static_cast<int64_t>(std::lround(value.GetNamedNumber(L"snoozeSeconds", 0.0)));
        const int64_t nowUtc =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        calendarSync.dismissReminder(eventKey, snoozeSec, nowUtc);
        if (selected == L"calendar:reminder") selected = L"music";
        markStateChanged();
        publish(false);
        response.SetNamedValue(L"calendarSync", calendarSyncSnapshot());
    } else if (command == L"joinCalendarMeeting") {
        const auto eventKey = wideToUtf8(field(value, L"eventId", field(value, L"occurrenceId", field(value, L"uid"))));
        std::string targetUrl = wideToUtf8(field(value, L"url"));
        if (targetUrl.empty() && !eventKey.empty()) {
            if (auto found = calendarSync.findSafeMeetingUrl(eventKey)) {
                targetUrl = *found;
            }
        }
        require(calendar_sync::isSafeMeetingUrl(targetUrl), L"仅允许打开安全的 HTTPS 会议链接");
        if (!testPipe()) {
            const std::wstring wUrl = utf8ToWide(targetUrl);
            ShellExecuteW(window, L"open", wUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        response.SetNamedValue(L"openedUrl", str(utf8ToWide(targetUrl)));
        response.SetNamedValue(L"calendarSync", calendarSyncSnapshot());
    } else if (command == L"toggleCalendarTodo") {
        const auto uid = wideToUtf8(field(value, L"uid", field(value, L"id")));
        require(!uid.empty(), L"缺少待办 UID");
        const bool done = value.GetNamedBoolean(L"completed", true);
        calendarSync.toggleTodoCompleted(uid, done);
        markStateChanged();
        response.SetNamedValue(L"calendarSync", calendarSyncSnapshot());
    } else if (command == L"focusResume")
        session(false, value, response);
    else if (command == L"focusResumeDismiss")
        resume = nullptr;
    else if (command == L"osdPreview" || command == L"notificationPreview" || command == L"devicePreview")
        preview(command, value);
    else
        throw L"当前原生版不支持该命令";
    publish(command != L"pageSeen" && command != L"settings");
    refreshStateRevision();
    SetEvent(server.wake.get());
}

void Model::hotkey() {
    unsigned hits = binding.poll();
    if (!hits || server.locked || server.fullscreen) return;
    if ((hits & QuickBinding::bit(HotkeySlot::islandToggleVisible)) != 0) {
        bool wasEnabled = enabled;
        if (!enabled) {
            enabled = true;
            if (practice.active) advancePractice(L"recover");
            publish(true);
            SetEvent(server.wake.get());
        }
        if (wasEnabled || server.manual) {
            PostMessageW(window, WM_HOTKEY, 3, 0);
        }
    }
    if (server.manual) return;
    if ((hits & QuickBinding::bit(HotkeySlot::quickReminder)) != 0) {
        PostMessageW(window, Settings::quickOpen, 0, 0);
    }
    if ((hits & QuickBinding::bit(HotkeySlot::islandExpand)) != 0) {
        PostMessageW(window, WM_HOTKEY, 1, 0);
    }
    if ((hits & QuickBinding::bit(HotkeySlot::islandCycle)) != 0) {
        PostMessageW(window, WM_HOTKEY, 4, 0);
    }
    if ((hits & QuickBinding::bit(HotkeySlot::clipboard)) != 0 && config.GetNamedBoolean(L"ClipboardEnabled", true)) {
        selected = L"clipboard";
        enabled = true;
        server.tier = 2;
        publish(true);
        PostMessageW(window, Settings::clipboardSummon, 0, 0);
        SetEvent(server.wake.get());
    }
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
            if (event.command == L"quickParse" || event.command == L"quickSave") {
                auto reply = std::make_shared<Settings::QuickReply>();
                reply->request = static_cast<unsigned>(event.revision);
                try {
                    require(!server.locked && !server.fullscreen && !server.manual, L"当前无法添加提醒");
                    if (event.command == L"quickParse") {
                        value.SetNamedValue(L"text", str(event.id));
                        dispatch(L"quickReminderPreview", value, response);
                        reply->token = field(response, L"previewToken");
                        reply->message = field(response, L"message") + L" · " + field(response, L"title");
                    } else {
                        value.SetNamedValue(L"previewToken", str(event.id));
                        value.SetNamedValue(L"clientRequestId", str(event.id));
                        dispatch(L"quickReminderCommit", value, response);
                        reply->saved = true;
                    }
                } catch (const wchar_t* message) {
                    reply->message = message;
                } catch (...) {
                    reply->message = L"提醒操作失败";
                }
                server.quickReply.store(reply);
                PostMessageW(window, Settings::quickReady, 0, 0);
            } else if (event.command == L"delivered") {
                auto item = std::ranges::find_if(deliveries, [&](const auto& pending) {
                    return pending.sequence == event.revision && pending.card.id == event.id;
                });
                if (item != deliveries.end()) {
                    auto delivered = std::move(*item);
                    deliveries.erase(item);
                    if (presenting == delivered.sequence) presenting = 0;
                    if (allowAlerts() && (server.media || testPipe())) {
                        auto category = delivered.kind == L"device"   ? L"Device"
                                        : delivered.kind == L"notice" ? L"Notification"
                                                                      : L"Todo";
                        try {
                            if (sounds.play(config, category, testPipe()) && testPipe()) ++mutedCues;
                        } catch (...) {
                            error = L"提示音播放失败";
                        }
                    }
                    if (delivered.record) {
                        const bool isActiveNotice = (delivered.sequence == activeNoticeDeliverySeq);
                        const bool markUnread = delivered.unread && !(isActiveNotice && activeNoticeInteracted);
                        auto recordedId = notifications.record(delivered.kind, delivered.card, tasks, markUnread);
                        if (isActiveNotice) activeNoticeHistoryId = std::move(recordedId);
                        publish(false);
                    }
                    SetEvent(server.wake.get());
                }
            } else if (event.command == L"lock" || event.command == L"unlock") {
                if (event.command == L"lock" && config.GetNamedBoolean(L"FocusPauseOnLock"))
                    session(true, value, response);
                publish();
            } else if (event.command == L"refresh")
                publish();
            else if (event.command == L"displays")
                refreshDisplays();
            else if (event.command == L"placement")
                rememberPosition();
            else if (event.command == L"caps" || event.command == L"num") {
                if (!enabled || server.manual || !server.osdEnabled || server.locked || server.fullscreen) continue;
                value.SetNamedValue(L"kind", str(event.command));
                value.SetNamedValue(L"on", flag(event.id == L"on"));
                preview(L"osdPreview", value);
                notice.detail = i18n::tr("island.card.notice.systemStatus", L"系统状态");
                noticeTimer.start(GetTickCount64(), 2500, timingConfig(),
                                  server.alertPaused.load(std::memory_order_acquire));
                publish(true);
            } else if (event.command == L"devicesReset") {
                deviceAlerts.clear();
                deviceMonitoring = false;
                telemetry.notifyDevicesReset();
            } else if (event.command == L"devicesChanged")
                telemetry.notifyDevicesChanged();
            else if (event.command == L"renderFault") {
                renderFaulted = true;
                renderFaultReason = event.id;
                renderFaultCount = static_cast<unsigned>(event.revision);
                const Text reason =
                    event.id.empty() ? i18n::tr("island.model.render.repeatedFailure", L"连续渲染失败") : event.id;
                error = i18n::trFormat("island.model.render.pausedWithReason", L"灵动岛渲染已暂停：{reason}",
                                       {{L"reason", reason}});
                SetEvent(server.wake.get());
            } else if (event.command == L"renderRecovered") {
                renderFaulted = false;
                renderFaultReason.clear();
                renderFaultCount = 0;
                const auto pausedPrefix = i18n::tr("island.model.render.paused", L"灵动岛渲染已暂停");
                if (error.starts_with(L"灵动岛渲染已暂停") || error.starts_with(pausedPrefix)) error.clear();
                SetEvent(server.wake.get());
            } else if (event.command == L"dismissNotice") {
                if (event.id == L"interacted") {
                    activeNoticeInteracted = true;
                    if (!activeNoticeHistoryId.empty()) {
                        notifications.markRead(activeNoticeHistoryId);
                    }
                    for (auto& pending : deliveries) {
                        if (pending.sequence == activeNoticeDeliverySeq) pending.unread = false;
                    }
                }
                noticeTimer.cancel();
                noticeKind.clear();
                activeNoticeHistoryId.clear();
                activeNoticeDeliverySeq = 0;
                activeNoticeInteracted = false;
                publish(false);
            } else if (event.command == L"idleWheelNext" || event.command == L"idleWheelPrev") {
                idleEngine.wheelStep(event.command == L"idleWheelNext" ? 1 : -1);
                publish(false);
            } else if (event.command == L"sideDockSnap") {
                if (!config.GetNamedBoolean(L"Floating", false) && config.GetNamedBoolean(L"dragToSideDock", true)) {
                    auto sd = config.GetNamedObject(L"sideDock", Object{});
                    sd.SetNamedValue(L"edge", str(event.id == L"Right" ? L"Right" : L"Left"));
                    if (event.revision >= 0.0 && event.revision <= 1.0)
                        sd.SetNamedValue(L"yRatio", num(event.revision));
                    config.SetNamedValue(L"sideDock", sd);
                    config.SetNamedValue(L"dockMode", str(L"Side"));
                    config.SetNamedValue(L"TaskbarModeEnabled", flag(false));
                    persistSettings(config);
                    publish(true);
                }
            } else if (event.command == L"sideDockDetach" || event.command == L"sideDockToTop") {
                config.SetNamedValue(L"dockMode", str(L"Top"));
                config.SetNamedValue(L"TaskbarModeEnabled", flag(false));
                if (event.command == L"sideDockToTop" && event.revision >= 0.05 && event.revision <= 0.95) {
                    config.SetNamedValue(L"CenterX", num(event.revision));
                }
                persistSettings(config);
                publish(true);
            } else if (event.command == L"topEdgeMoveX") {
                if (event.revision >= 0.05 && event.revision <= 0.95) {
                    config.SetNamedValue(L"CenterX", num(event.revision));
                    persistSettings(config);
                    publish(false);
                }
            } else if (event.command == L"sideDockMoveY") {
                auto sd = config.GetNamedObject(L"sideDock", Object{});
                sd.SetNamedValue(L"yRatio", num(std::clamp(event.revision, 0.0, 1.0)));
                config.SetNamedValue(L"sideDock", sd);
                persistSettings(config);
                publish(false);
            } else if (event.command == L"activateApp") {
                if (!testPipe() && !event.id.empty()) activateApplication(event.id);
            } else if (event.command == L"favoriteTrack") {
                if (!testPipe()) {
                    if (auto live = server.live.load()) favoriteNeteaseTrack(live->title, live->source, true);
                }
            } else if (event.command == L"pluginCardClick") {
                if (selected == L"calendar:reminder") {
                    const auto slash = event.id.find(L'/');
                    const auto actionId = (slash != Text::npos) ? event.id.substr(slash + 1) : event.id;
                    const int64_t nowUtc = std::chrono::duration_cast<std::chrono::seconds>(
                                               std::chrono::system_clock::now().time_since_epoch())
                                               .count();
                    TIME_ZONE_INFORMATION tzi{};
                    const DWORD tzRes = GetTimeZoneInformation(&tzi);
                    const int tzOffsetSec =
                        -(tzi.Bias + (tzRes == TIME_ZONE_ID_DAYLIGHT ? tzi.DaylightBias : tzi.StandardBias)) * 60;
                    const auto calSnap = calendarSync.buildSnapshot(nowUtc, tzOffsetSec);
                    if (calSnap.activeReminder.has_value()) {
                        const auto& rem = *calSnap.activeReminder;
                        if (actionId == L"join" && calendar_sync::isSafeMeetingUrl(rem.meetingUrl)) {
                            if (!testPipe()) {
                                const std::wstring wUrl = utf8ToWide(rem.meetingUrl);
                                ShellExecuteW(window, L"open", wUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                            }
                            extensionFeedback = L"正在打开会议链接…";
                        } else if (actionId == L"snooze") {
                            calendarSync.dismissReminder(rem.occurrenceId, 300, nowUtc);
                            selected = L"music";
                            extensionFeedback = L"已延后 5 分钟提醒";
                        } else if (actionId == L"dismiss") {
                            calendarSync.dismissReminder(rem.occurrenceId, 0, nowUtc);
                            selected = L"music";
                            extensionFeedback = L"已忽略本次会前提醒";
                        }
                        extensionFeedbackId = L"calendar:reminder";
                        extensionFeedbackTimer.start(GetTickCount64(), 2600, timingConfig(),
                                                     server.alertPaused.load(std::memory_order_acquire));
                        markStateChanged();
                        publish(false);
                        SetEvent(server.wake.get());
                    }
                    continue;
                }
                if (selected.starts_with(L"pcard:")) {
                    auto rest = selected.substr(6);
                    auto colon = rest.find(L':');
                    auto slash = event.id.find(L'/');
                    if (colon != Text::npos && slash != Text::npos) {
                        const auto pId = rest.substr(0, colon);
                        const auto cId = rest.substr(colon + 1);
                        const auto aId = event.id.substr(slash + 1);
                        std::string errMsg;
                        auto evt = pluginCards.triggerAction(wideToUtf8(pId), wideToUtf8(cId), wideToUtf8(aId),
                                                             static_cast<std::int64_t>(GetTickCount64()), {}, &errMsg);
                        extensionFeedback =
                            evt ? L"插件操作已触发" : (errMsg.empty() ? L"插件操作失败" : utf8ToWide(errMsg));
                        extensionFeedbackId = selected;
                        extensionFeedbackTimer.start(GetTickCount64(), 2600, timingConfig(),
                                                     server.alertPaused.load(std::memory_order_acquire));
                        markStateChanged();
                        publish(false);
                        SetEvent(server.wake.get());
                    }
                    continue;
                }
                auto separator = event.id.find(L'/');
                if (separator == Text::npos || selected != L"plugin:" + event.id.substr(0, separator)) continue;
                value.SetNamedValue(L"pluginId", str(event.id.substr(0, separator)));
                value.SetNamedValue(L"surface", str(L"island"));
                value.SetNamedValue(L"actionId", str(event.id.substr(separator + 1)));
                try {
                    dispatch(L"pluginActionInvoke", value, response);
                    extensionFeedback = L"操作已提交";
                } catch (const wchar_t* message) {
                    extensionFeedback = message;
                } catch (...) {
                    extensionFeedback = L"插件操作失败";
                }
                extensionFeedbackId = L"plugin:" + event.id.substr(0, separator);
                extensionFeedbackTimer.start(GetTickCount64(), 2600, timingConfig(),
                                             server.alertPaused.load(std::memory_order_acquire));
                publish(false);
                SetEvent(server.wake.get());
            } else if (event.command == L"islandCycle")
                dispatch(event.command, num(event.revision), response);
            else if (event.command == L"stripExpand") {
                // 常驻长条按格/子药丸展开：支持方案 A 媒体/遥测/天气时钟及待办/AI 额度/通知收件箱
                Text target;
                if (event.id == L"todo")
                    target = L"todos";
                else if (event.id == L"ai_quota")
                    target = L"quota";
                else if (event.id == L"notifications")
                    target = L"inbox";
                else if (event.id == L"music" || event.id == L"media")
                    target = L"music";
                else if (event.id == L"weather" || event.id == L"clock" || event.id == L"env_clock_weather")
                    target = L"weather";
                else if (event.id == L"telemetry" || event.id == L"system_load")
                    target = L"system";
                if (target.empty()) continue;
                if (target == L"system") {
                    if (std::ranges::find(components, L"weather") != components.end()) {
                        selected = L"weather";
                    }
                    enabled = true;
                    server.tier = 2;
                    publish(false);
                    SetEvent(server.wake.get());
                    continue;
                }
                if (target != L"inbox" && target != L"music" &&
                    std::ranges::find(components, target) == components.end())
                    continue;
                selected = target;
                enabled = true;
                server.tier = 2;
                publish(false);
                SetEvent(server.wake.get());
            } else if (event.command == L"toggleMicMute") {
                SystemMetrics mic;
                if (mic.toggleMicMute()) metrics.micMuted = mic.micMuted;
                telemetry.requestImmediateMetrics();
                publish(false);
                SetEvent(server.wake.get());
            } else if (event.command == L"apiDisplayChoice") {
                auto separator = event.id.rfind(L'/');
                if (separator == Text::npos || separator == 0) continue;
                auto suffix = View(event.id).substr(separator + 1);
                if (suffix.size() != 1 || suffix[0] < L'0' || suffix[0] > L'3') continue;
                value.SetNamedValue(L"id", str(event.id.substr(0, separator)));
                value.SetNamedValue(L"index", num(static_cast<double>(suffix[0] - L'0')));
                try {
                    dispatch(L"apiDisplayChoice", value, response);
                    extensionFeedback = L"已选择：" + field(response, L"option");
                } catch (const wchar_t* message) {
                    extensionFeedback = message;
                } catch (...) {
                    extensionFeedback = L"选项操作失败";
                }
                extensionFeedbackId = L"api:" + event.id.substr(0, separator);
                extensionFeedbackTimer.start(GetTickCount64(), 2600, timingConfig(),
                                             server.alertPaused.load(std::memory_order_acquire));
                publish(false);
                SetEvent(server.wake.get());
            } else if (event.command == L"apiDisplayOpen") {
                if (!testPipe()) {
                    auto link = extensions.displayLink(event.id);
                    if (!link.empty()) openSafeDisplayLink(link);
                }
            } else if (event.command == L"shelfDragEnter") {
                if (shelfStore.config().enabled) {
                    if (!shelfDragActive) {
                        if (selected != L"shelf") shelfPrevSelected = selected;
                        shelfDragActive = true;
                    }
                    selected = L"shelf";
                    enabled = true;
                    if (shelfStore.config().autoExpandOnDrag) server.tier = 2;
                    publish(true);
                    SetEvent(server.wake.get());
                }
            } else if (event.command == L"shelfDragLeave") {
                shelfDragActive = false;
                if (shelfStore.empty() && selected == L"shelf") {
                    selected = shelfPrevSelected.empty() ? L"music" : shelfPrevSelected;
                }
                publish(false);
                SetEvent(server.wake.get());
            } else if (event.command == L"shelfDropPaths") {
                shelfDragActive = false;
                if (!event.paths.empty() && shelfStore.config().enabled) {
                    const uint64_t nowUnixSec =
                        static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                                  std::chrono::system_clock::now().time_since_epoch())
                                                  .count());
                    const size_t totalDropped = event.paths.size();
                    const size_t accepted = shelfStore.addPaths(event.paths, !testPipe(), nowUnixSec);
                    const size_t skipped = totalDropped > accepted ? (totalDropped - accepted) : 0;
                    if (accepted == 0) {
                        shelf::TransferStatus st;
                        st.error = i18n::tr("island.card.shelf.err.dropRejected", L"拖入路径不受支持或已被安全拦截");
                        shelfStore.setTransferStatus(std::move(st));
                        shelfStatusUntil = GetTickCount64() + 5000;
                        if (shelfStore.empty() && selected == L"shelf") {
                            selected = shelfPrevSelected.empty() ? L"music" : shelfPrevSelected;
                        }
                    } else {
                        if (skipped > 0) {
                            shelf::TransferStatus st;
                            st.message =
                                i18n::trFormat("island.card.shelf.warn.dropPartial", L"已跳过 {count} 个不受支持路径",
                                               {{L"count", std::to_wstring(skipped)}});
                            shelfStore.setTransferStatus(std::move(st));
                            shelfStatusUntil = GetTickCount64() + 5000;
                        } else {
                            shelfStore.setTransferStatus({});
                            shelfStatusUntil = 0;
                        }
                        selected = L"shelf";
                        enabled = true;
                        server.tier = 2;
                        if (shelfStore.config().persistOnExit) saveShelf();
                    }
                } else if (shelfStore.empty() && selected == L"shelf") {
                    selected = shelfPrevSelected.empty() ? L"music" : shelfPrevSelected;
                }
                publish(true);
                SetEvent(server.wake.get());
            } else if (event.command == L"shelfToggleMode") {
                auto nextMode = (shelfStore.config().mode == shelf::TransferMode::Copy) ? shelf::TransferMode::Move
                                                                                        : shelf::TransferMode::Copy;
                value.SetNamedValue(L"mode", str(shelf::modeToString(nextMode)));
                dispatch(L"shelfSetMode", value, response);
            } else if (event.command == L"shelfRemove") {
                if (!shelfStore.status().busy) {
                    shelfStore.setTransferStatus({});
                    shelfStatusUntil = 0;
                }
                value.SetNamedValue(L"id", str(event.id));
                dispatch(L"shelfRemove", value, response);
            } else if (event.command == L"shelfClear") {
                if (!shelfStore.status().busy) {
                    shelfStore.setTransferStatus({});
                    shelfStatusUntil = 0;
                }
                dispatch(L"shelfClear", value, response);
            } else if (event.command == L"shelfOpenItem") {
                if (!testPipe()) {
                    if (const auto* item = shelfStore.findById(event.id)) {
                        if (!dnd::openPathInShell(window, item->path)) {
                            shelfStore.validateAll();
                            shelf::TransferStatus st;
                            const auto* refreshed = shelfStore.findById(event.id);
                            if (!refreshed || refreshed->missing) {
                                st.error = i18n::tr("island.card.shelf.err.missing", L"文件不存在，已标记为缺失");
                            } else if (!refreshed->isDirectory && !shelf::isSafeShelfOpenPath(refreshed->path)) {
                                st.error = i18n::tr("island.card.shelf.err.blocked",
                                                    L"已拦截危险类型，请右键在资源管理器中显示");
                            } else {
                                st.error = i18n::tr("island.card.shelf.err.openFailed",
                                                    L"无法打开文件，请右键在资源管理器中显示");
                            }
                            shelfStore.setTransferStatus(std::move(st));
                            shelfStatusUntil = GetTickCount64() + 5000;
                            publish(false);
                            SetEvent(server.wake.get());
                        } else if (!shelfStore.status().busy &&
                                   (!shelfStore.status().error.empty() || !shelfStore.status().message.empty())) {
                            shelfStore.setTransferStatus({});
                            shelfStatusUntil = 0;
                            publish(false);
                            SetEvent(server.wake.get());
                        }
                    }
                }
            } else if (event.command == L"shelfRevealItem") {
                if (!testPipe()) {
                    if (const auto* item = shelfStore.findById(event.id)) {
                        if (!dnd::revealPathInExplorer(item->path)) {
                            shelfStore.validateAll();
                            shelf::TransferStatus st;
                            st.error = i18n::tr("island.card.shelf.err.missing", L"文件不存在，已标记为缺失");
                            shelfStore.setTransferStatus(std::move(st));
                            shelfStatusUntil = GetTickCount64() + 5000;
                            publish(false);
                            SetEvent(server.wake.get());
                        } else if (!shelfStore.status().busy &&
                                   (!shelfStore.status().error.empty() || !shelfStore.status().message.empty())) {
                            shelfStore.setTransferStatus({});
                            shelfStatusUntil = 0;
                            publish(false);
                            SetEvent(server.wake.get());
                        }
                    }
                }
            } else if (event.command == L"shelfValidate") {
                shelfStore.validateAll();
                shelfStore.pruneMissing();
                if (shelfStore.empty() && selected == L"shelf" && !shelfDragActive) {
                    selected = shelfPrevSelected.empty() ? L"music" : shelfPrevSelected;
                }
                publish(false);
                SetEvent(server.wake.get());
            } else if (event.command == L"clipboardCaptured") {
                drainClipboardCaptured();
            } else if (event.command == L"clipboardWriteFailed") {
                clipboardFeedback = i18n::tr("island.card.clipboard.err.writeFailed", L"写入系统剪贴板失败，请重试");
                clipboardFeedbackUntil = GetTickCount64() + 4000;
                publish(false);
                SetEvent(server.wake.get());
            } else if (event.command == L"clipboardCopy" || event.command == L"clipboardCopyPaste") {
                value.SetNamedValue(L"id", str(event.id));
                value.SetNamedValue(L"autoPaste",
                                    flag(event.command == L"clipboardCopyPaste" && clipboard.policy().autoPaste));
                dispatch(L"clipboardCopy", value, response);
            } else if (event.command == L"clipboardPin" || event.command == L"clipboardDelete") {
                value.SetNamedValue(L"id", str(event.id));
                dispatch(event.command, value, response);
            } else if (event.command == L"clipboardClearUnpinned" || event.command == L"clipboardTogglePause") {
                dispatch(event.command, value, response);
            } else if (event.command == L"aiSessionAck") {
                value.SetNamedValue(L"id", str(event.id));
                dispatch(L"aiSessionAck", value, response);
            } else if (event.command == L"aiSessionAckAll") {
                value.SetNamedValue(L"all", flag(true));
                dispatch(L"aiSessionAck", value, response);
            } else if (event.command == L"aiSessionDismiss") {
                value.SetNamedValue(L"id", str(event.id));
                dispatch(L"aiSessionDismiss", value, response);
            } else if (event.command == L"aiSessionRefresh") {
                dispatch(L"aiSessionRefresh", value, response);
            } else if (event.command == L"aiSessionApprove") {
                value.SetNamedValue(L"sessionId", str(event.id));
                value.SetNamedValue(L"decision", str(L"approve"));
                dispatch(L"aiSessionApprovalDecision", value, response);
            } else if (event.command == L"aiSessionReject") {
                value.SetNamedValue(L"sessionId", str(event.id));
                value.SetNamedValue(L"decision", str(L"reject"));
                dispatch(L"aiSessionApprovalDecision", value, response);
            } else if (event.command == L"aiSessionFocus") {
                value.SetNamedValue(L"sessionId", str(event.id));
                dispatch(L"aiSessionFocusWindow", value, response);
            } else if (event.command == L"imMarkRead") {
                value.SetNamedValue(L"conversationId", str(event.id));
                dispatch(L"imAggregatorMarkRead", value, response);
            } else if (event.command == L"imMarkAllRead") {
                dispatch(L"imAggregatorMarkAllRead", value, response);
            } else if (event.command == L"imClearRead") {
                dispatch(L"imAggregatorClearRead", value, response);
            } else if (event.command == L"imFocusWindow") {
                value.SetNamedValue(L"conversationId", str(event.id));
                dispatch(L"imAggregatorFocusWindow", value, response);
            } else if (event.command == L"closeTodoIsland") {
                value.SetNamedValue(L"key", str(L"TodoIslandEnabled"));
                value.SetNamedValue(L"value", flag(false));
                dispatch(L"update", value, response);
            } else if (event.command == L"translation") {
                value.SetNamedValue(L"key", str(L"Translation"));
                value.SetNamedValue(L"value", flag(!config.GetNamedBoolean(L"Translation")));
                dispatch(L"update", value, response);
            } else if (event.command == L"timerCreate") {
                value.SetNamedValue(L"mode", str(event.id));
                dispatch(event.command, value, response);
            } else if (event.revision > 0) {
                value.SetNamedValue(L"id", str(event.id));
                value.SetNamedValue(L"revision", num(event.revision));
                value.SetNamedValue(L"action", str(event.command));
                dispatch(L"timerAction", value, response);
            } else {
                value.SetNamedValue(L"id", str(event.id));
                if (event.command == L"todoSnooze") value.SetNamedValue(L"minutes", num(10));
                dispatch(event.command, value, response);
            }
        } catch (const wchar_t* message) {
            error = message;
        } catch (...) {
            error = L"操作失败";
        }
    }
    if (!queue.empty()) refreshStateRevision();
}

void Model::flush(bool shutdown) {
    if (shutdown) {
        if (shelfTransferWorker.joinable()) shelfTransferWorker.join();
        pollShelfTransfer();
        if (shelfStore.config().persistOnExit) {
            saveShelf();
        } else {
            shelfStore.clear();
            if (!directory.empty()) {
                std::error_code ec;
                std::filesystem::remove(directory / L"shelf.json", ec);
            }
        }
    } else {
        pollShelfTransfer();
        if (shelfStore.config().persistOnExit) {
            saveShelf();
        }
    }
    if (dirtyTimers && focus.timers.error.empty()) {
        focus.timers.commit(focus.timers.items);
        dirtyTimers = false;
    }
    if (dirtyClipboardPins) {
        saveClipboardPins();
    }
    stats.flush();
    automation.flush();
}

Object Model::clipboardSnapshot(std::wstring_view query) const {
    const auto& p = clipboard.policy();
    Object out;
    out.SetNamedValue(L"enabled", flag(p.enabled));
    out.SetNamedValue(L"paused", flag(p.paused));
    out.SetNamedValue(L"autoPaste", flag(p.autoPaste));
    out.SetNamedValue(L"ignoreSensitive", flag(p.ignoreSensitive));
    out.SetNamedValue(L"historyLimit", num(static_cast<double>(p.historyLimit)));
    out.SetNamedValue(L"hotkey", str(field(config, L"ClipboardHotkey", L"Ctrl+Shift+V")));
    out.SetNamedValue(L"hotkeyActive", flag(binding.active(HotkeySlot::clipboard)));
    out.SetNamedValue(L"hotkeyError", clipboardHotkeyError.empty() ? nil() : str(clipboardHotkeyError));
    out.SetNamedValue(L"totalCount", num(static_cast<double>(clipboard.totalCount())));
    out.SetNamedValue(L"pinnedCount", num(static_cast<double>(clipboard.pinnedCount())));
    out.SetNamedValue(L"unpinnedCount", num(static_cast<double>(clipboard.unpinnedCount())));
    Array excluded;
    for (const auto& app : p.excludedApps)
        excluded.Append(str(app));
    out.SetNamedValue(L"excludedApps", excluded);
    Array items;
    const auto list = query.empty() ? clipboard.entries() : clipboard.query(query);
    const size_t limit = std::min<size_t>(list.size(), 30u);
    for (size_t i = 0; i < limit; ++i) {
        const auto& e = list[i];
        Object row;
        row.SetNamedValue(L"id", str(e.id));
        const wchar_t* kindStr =
            e.kind == ClipboardKind::files ? L"files" : (e.kind == ClipboardKind::image ? L"image" : L"text");
        row.SetNamedValue(L"kind", str(kindStr));
        row.SetNamedValue(L"preview", str(e.preview));
        row.SetNamedValue(L"sourceApp", str(e.sourceApp));
        row.SetNamedValue(L"timeLabel", str(e.timeLabel));
        row.SetNamedValue(L"byteSize", num(static_cast<double>(e.byteSize)));
        row.SetNamedValue(L"timestampMs", num(static_cast<double>(e.timestampMs)));
        row.SetNamedValue(L"pinned", flag(e.pinned));
        row.SetNamedValue(L"truncated", flag(e.truncated));
        row.SetNamedValue(L"restorable", flag(e.isRestorable()));
        items.Append(row);
    }
    out.SetNamedValue(L"items", items);
    return out;
}

void Model::loadUnreadInboxConfig() {
    unread_inbox::UnreadInboxConfig cfg{};
    if (config.HasKey(L"UnreadInbox") && config.Lookup(L"UnreadInbox").ValueType() == JsonValueType::Object) {
        auto obj = config.GetNamedObject(L"UnreadInbox");
        cfg.enabled = obj.GetNamedBoolean(L"enabled", true);
        cfg.maxItems = static_cast<size_t>(std::clamp(
            obj.GetNamedNumber(L"maxItems", 100.), static_cast<double>(unread_inbox::UnreadInboxConfig::kMinMaxItems),
            static_cast<double>(unread_inbox::UnreadInboxConfig::kMaxMaxItems)));
        cfg.autoMarkReadOnClick = obj.GetNamedBoolean(L"autoMarkReadOnClick", true);
        cfg.includeIm = obj.GetNamedBoolean(L"includeIm", true);
        cfg.includeSystem = obj.GetNamedBoolean(L"includeSystem", true);
        cfg.includeMail = obj.GetNamedBoolean(L"includeMail", true);
        cfg.includePlugin = obj.GetNamedBoolean(L"includePlugin", true);
        cfg.collectDuringDnd = obj.GetNamedBoolean(L"collectDuringDnd", true);
        if (obj.HasKey(L"mutedSources") && obj.Lookup(L"mutedSources").ValueType() == JsonValueType::Array) {
            for (auto entry : obj.GetNamedArray(L"mutedSources")) {
                if (entry.ValueType() == JsonValueType::String) {
                    std::string s = wideToUtf8(Text(entry.GetString()));
                    if (!s.empty()) cfg.mutedSources.push_back(std::move(s));
                }
            }
        }
    }
    cfg.clamp();
    unreadInbox.setConfig(cfg);
}

Object Model::unreadInboxSnapshot(unread_inbox::InboxSource filter) const {
    const auto snap = unreadInbox.buildSnapshot(filter);
    const auto& cfg = snap.config;
    Object out;
    out.SetNamedValue(L"enabled", flag(cfg.enabled));
    out.SetNamedValue(L"maxItems", num(static_cast<double>(cfg.maxItems)));
    out.SetNamedValue(L"autoMarkReadOnClick", flag(cfg.autoMarkReadOnClick));
    out.SetNamedValue(L"includeIm", flag(cfg.includeIm));
    out.SetNamedValue(L"includeSystem", flag(cfg.includeSystem));
    out.SetNamedValue(L"includeMail", flag(cfg.includeMail));
    out.SetNamedValue(L"includePlugin", flag(cfg.includePlugin));
    out.SetNamedValue(L"collectDuringDnd", flag(cfg.collectDuringDnd));
    Array muted;
    for (const auto& m : cfg.mutedSources)
        muted.Append(str(utf8ToWide(m)));
    out.SetNamedValue(L"mutedSources", muted);
    out.SetNamedValue(L"totalUnread", num(static_cast<double>(snap.totalUnread)));
    out.SetNamedValue(L"imUnread", num(static_cast<double>(snap.imUnread)));
    out.SetNamedValue(L"systemUnread", num(static_cast<double>(snap.systemUnread)));
    out.SetNamedValue(L"mailUnread", num(static_cast<double>(snap.mailUnread)));
    out.SetNamedValue(L"pluginUnread", num(static_cast<double>(snap.pluginUnread)));
    Array items;
    const size_t limit = std::min<size_t>(snap.items.size(), 50u);
    for (size_t i = 0; i < limit; ++i) {
        const auto& it = snap.items[i];
        Object row;
        row.SetNamedValue(L"id", str(utf8ToWide(it.id)));
        row.SetNamedValue(L"source", str(utf8ToWide(it.sourceKey)));
        row.SetNamedValue(L"appName", str(utf8ToWide(it.appName)));
        row.SetNamedValue(L"title", str(utf8ToWide(it.title)));
        row.SetNamedValue(L"body", str(utf8ToWide(it.body)));
        row.SetNamedValue(L"imConversationId", str(utf8ToWide(it.imConversationId)));
        row.SetNamedValue(L"timestampSec", num(static_cast<double>(it.timestampSec)));
        row.SetNamedValue(L"duplicateCount", num(static_cast<double>(it.duplicateCount)));
        row.SetNamedValue(L"unread", flag(it.unread));
        row.SetNamedValue(L"collectedSilently", flag(it.collectedSilently));
        items.Append(row);
    }
    out.SetNamedValue(L"items", items);
    return out;
}

Object Model::shelfSnapshot() const {
    const auto& cfg = shelfStore.config();
    Object out;
    out.SetNamedValue(L"enabled", flag(cfg.enabled));
    out.SetNamedValue(L"autoExpandOnDrag", flag(cfg.autoExpandOnDrag));
    out.SetNamedValue(L"mode", str(shelf::modeToString(cfg.mode)));
    out.SetNamedValue(L"maxItems", num(static_cast<double>(cfg.maxItems)));
    out.SetNamedValue(L"ttlMinutes", num(static_cast<double>(cfg.ttlMinutes)));
    out.SetNamedValue(L"clearOnExit", flag(cfg.clearOnExit));
    out.SetNamedValue(L"persist", flag(cfg.persistOnExit));
    out.SetNamedValue(L"showPreviewBadge", flag(cfg.showPreviewBadge));
    out.SetNamedValue(L"count", num(static_cast<double>(shelfStore.size())));
    const uint64_t totalBytes = shelfStore.totalSizeBytes();
    out.SetNamedValue(L"totalSizeBytes", num(static_cast<double>(totalBytes)));
    out.SetNamedValue(L"totalSizeText", str(shelf::formatByteSize(totalBytes)));
    out.SetNamedValue(L"oversizedWarning", flag(shelfStore.exceedsTotalSizeLimit()));
    out.SetNamedValue(L"revision", num(static_cast<double>(shelfStore.revision())));
    out.SetNamedValue(L"busy", flag(shelfStore.status().busy));
    out.SetNamedValue(L"status", str(shelfStore.status().message));
    out.SetNamedValue(L"error", str(shelfStore.status().error));
    Array items;
    for (const auto& item : shelfStore.items()) {
        Object row;
        row.SetNamedValue(L"id", str(item.id));
        row.SetNamedValue(L"path", str(item.path));
        row.SetNamedValue(L"name", str(item.displayName));
        row.SetNamedValue(L"fileType", str(item.fileType));
        row.SetNamedValue(L"size", num(static_cast<double>(item.sizeBytes)));
        row.SetNamedValue(L"sizeText",
                          str(item.isDirectory ? i18n::trFormat("island.shelf.dirSizeText", L"{count} 项 · {size}",
                                                                {{L"count", std::to_wstring(item.fileCount)},
                                                                 {L"size", shelf::formatByteSize(item.sizeBytes)}})
                                               : shelf::formatByteSize(item.sizeBytes)));
        row.SetNamedValue(L"stagedAtSec", num(static_cast<double>(item.stagedAtSec)));
        row.SetNamedValue(L"oversized", flag(shelfStore.exceedsSingleFileLimit(item)));
        row.SetNamedValue(L"fileCount", num(static_cast<double>(item.fileCount)));
        row.SetNamedValue(L"isDirectory", flag(item.isDirectory));
        row.SetNamedValue(L"missing", flag(item.missing));
        items.Append(row);
    }
    out.SetNamedValue(L"items", items);
    return out;
}

void Model::loadShelf() {
    if (config.HasKey(L"FileShelf") && config.Lookup(L"FileShelf").ValueType() == JsonValueType::Object) {
        auto scfg = config.GetNamedObject(L"FileShelf");
        shelf::ShelfConfig nextCfg = shelfStore.config();
        nextCfg.enabled = scfg.GetNamedBoolean(L"enabled", true);
        nextCfg.autoExpandOnDrag = scfg.GetNamedBoolean(L"autoExpandOnDrag", true);
        auto modeStr = field(scfg, L"mode", L"");
        if (modeStr.empty()) modeStr = field(scfg, L"transferMode", L"copy");
        nextCfg.mode = shelf::modeFromString(modeStr);
        nextCfg.maxItems = static_cast<size_t>(
            std::clamp(scfg.GetNamedNumber(L"maxItems", static_cast<double>(shelf::kDefaultMaxItems)),
                       static_cast<double>(shelf::kMinMaxItems), static_cast<double>(shelf::kMaxMaxItems)));
        double ttlVal = 0.;
        if (scfg.HasKey(L"ttlMinutes") && scfg.Lookup(L"ttlMinutes").ValueType() == JsonValueType::Number) {
            ttlVal = scfg.GetNamedNumber(L"ttlMinutes", 0.);
        } else if (scfg.HasKey(L"autoExpireMinutes") &&
                   scfg.Lookup(L"autoExpireMinutes").ValueType() == JsonValueType::Number) {
            ttlVal = scfg.GetNamedNumber(L"autoExpireMinutes", 0.);
        }
        nextCfg.ttlMinutes = static_cast<uint32_t>(std::clamp(ttlVal, 0., static_cast<double>(shelf::kMaxTtlMinutes)));
        if (scfg.HasKey(L"clearOnExit") && scfg.Lookup(L"clearOnExit").ValueType() == JsonValueType::Boolean) {
            nextCfg.clearOnExit = scfg.GetNamedBoolean(L"clearOnExit", true);
            nextCfg.persistOnExit = !nextCfg.clearOnExit;
        } else {
            nextCfg.persistOnExit = scfg.GetNamedBoolean(L"persist", false);
            nextCfg.clearOnExit = !nextCfg.persistOnExit;
        }
        nextCfg.showPreviewBadge = scfg.GetNamedBoolean(L"showPreviewBadge", true);
        shelfStore.setConfig(nextCfg);
    }
    if (!shelfStore.config().persistOnExit || directory.empty()) return;
    try {
        auto file = directory / L"shelf.json";
        if (!std::filesystem::exists(file)) return;
        auto obj = Object::Parse(readJson(file));
        if (obj.HasKey(L"paths") && obj.Lookup(L"paths").ValueType() == JsonValueType::Array) {
            auto arr = obj.GetNamedArray(L"paths");
            std::vector<std::wstring> paths;
            for (unsigned i = arr.Size(); i > 0; --i) {
                if (arr.GetAt(i - 1).ValueType() == JsonValueType::String) {
                    paths.push_back(Text(arr.GetStringAt(i - 1)));
                }
            }
            if (!paths.empty()) shelfStore.addPaths(paths, !testPipe());
        }
    } catch (...) {}
}

void Model::saveShelf() {
    if (directory.empty()) return;
    try {
        Object out;
        Array arr;
        for (const auto& item : shelfStore.items())
            arr.Append(str(item.path));
        out.SetNamedValue(L"paths", arr);
        saveJson(directory / L"shelf.json", out);
    } catch (...) {}
}

void Model::pollShelfTransfer() {
    ShelfTransferResult done;
    {
        std::scoped_lock lock(shelfTransferLock);
        if (!shelfTransferResult.ready) return;
        done = std::move(shelfTransferResult);
        shelfTransferResult = {};
    }
    if (!done.paths.empty()) {
        shelfStore.addPaths(done.paths, !testPipe());
    }
    shelf::TransferStatus st;
    st.busy = false;
    st.message = std::move(done.message);
    st.error = std::move(done.error);
    shelfStore.setTransferStatus(std::move(st));
    if (shelfStore.config().persistOnExit) saveShelf();
    publish(false);
    SetEvent(server.wake.get());
}

void Model::startShelfTransfer(std::vector<std::wstring> paths, Text targetFolder, shelf::DropAction action) {
    if (shelfTransferWorker.joinable()) shelfTransferWorker.join();
    shelf::TransferStatus busy;
    busy.busy = true;
    busy.total = paths.size();
    busy.message = (action == shelf::DropAction::MoveToFolder)
                       ? i18n::tr("island.shelf.status.moving", L"正在移动文件…")
                       : i18n::tr("island.shelf.status.copying", L"正在复制文件…");
    shelfStore.setTransferStatus(busy);
    shelfTransferWorker =
        std::jthread([this, paths = std::move(paths), targetFolder = std::move(targetFolder), action]() {
            std::vector<std::wstring> routed;
            std::wstring err;
            bool ok = dnd::transferPathsToFolder(paths, targetFolder, action, routed, err);
            {
                std::scoped_lock lock(shelfTransferLock);
                shelfTransferResult.ready = true;
                shelfTransferResult.ok = ok;
                shelfTransferResult.paths = std::move(routed);
                shelfTransferResult.error = std::move(err);
                shelfTransferResult.message = ok ? (action == shelf::DropAction::MoveToFolder
                                                        ? i18n::tr("island.shelf.status.moved", L"已移动到目标目录")
                                                        : i18n::tr("island.shelf.status.copied", L"已复制到目标目录"))
                                                 : L"";
            }
            server.send(L"refresh");
            SetEvent(server.wake.get());
        });
}

void Model::loadAiSessionConfig() {
    auto obj = config.GetNamedObject(L"AiSessionMonitor", Object{});
    ai_session::MonitorConfig cfg;
    cfg.enabled = obj.GetNamedBoolean(L"enabled", true);
    cfg.watchPath = wideToUtf8(field(obj, L"watchPath", L""));
    cfg.watchDirectoryEnabled = obj.GetNamedBoolean(L"watchDirectoryEnabled", true);
    cfg.claudeCode = obj.GetNamedBoolean(L"claudeCode", true);
    cfg.codex = obj.GetNamedBoolean(L"codex", true);
    cfg.geminiCli = obj.GetNamedBoolean(L"geminiCli", true);
    cfg.notifyAwaitingApproval = obj.GetNamedBoolean(L"notifyAwaitingApproval", true);
    cfg.notifyCompleted = obj.GetNamedBoolean(L"notifyCompleted", true);
    cfg.notifyFailed = obj.GetNamedBoolean(L"notifyFailed", true);
    cfg.autoHideCompletedSeconds =
        static_cast<int>(std::lround(obj.GetNamedNumber(L"autoHideCompletedSeconds", 300.0)));
    aiSessions.setConfig(cfg);
    auto paths = aiSessionScanPaths();
    if (!paths.watchDir.empty()) {
        aiSessions.setDecisionDirectory(paths.watchDir / L"decisions");
    }
    aiSessionWorker.updateConfig(cfg, paths);
}

ai_session::ScanPaths Model::aiSessionScanPaths() const {
    ai_session::ScanPaths paths;
    const auto& cfg = aiSessions.config();
    if (!cfg.watchPath.empty()) {
        paths.watchDir = Path(utf8ToWide(cfg.watchPath));
    } else if (!directory.empty()) {
        paths.watchDir = directory / L"ai-sessions";
    }
    if (!testPipe()) {
        auto up = environment(L"USERPROFILE");
        auto codexHome = environment(L"CODEX_HOME");
        if (!up.empty()) {
            paths.claudeDir = Path(up) / L".claude";
            paths.geminiDir = Path(up) / L".gemini";
            paths.codexDir = codexHome.empty() ? (Path(up) / L".codex") : Path(codexHome);
        } else if (!codexHome.empty()) {
            paths.codexDir = Path(codexHome);
        }
    }
    return paths;
}

Object Model::aiSessionSnapshot() const {
    const auto nowUnixSec =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    auto snap = aiSessions.buildUnifiedSnapshot(quotaMonitor.quotaInputs(), nowUnixSec);
    const auto& cfg = aiSessions.config();

    Object settingsObj;
    settingsObj.SetNamedValue(L"enabled", flag(cfg.enabled));
    settingsObj.SetNamedValue(L"watchPath", str(utf8ToWide(cfg.watchPath)));
    settingsObj.SetNamedValue(L"watchDirectoryEnabled", flag(cfg.watchDirectoryEnabled));
    settingsObj.SetNamedValue(L"claudeCode", flag(cfg.claudeCode));
    settingsObj.SetNamedValue(L"codex", flag(cfg.codex));
    settingsObj.SetNamedValue(L"geminiCli", flag(cfg.geminiCli));
    settingsObj.SetNamedValue(L"notifyAwaitingApproval", flag(cfg.notifyAwaitingApproval));
    settingsObj.SetNamedValue(L"notifyCompleted", flag(cfg.notifyCompleted));
    settingsObj.SetNamedValue(L"notifyFailed", flag(cfg.notifyFailed));
    settingsObj.SetNamedValue(L"autoHideCompletedSeconds", num(static_cast<double>(cfg.autoHideCompletedSeconds)));

    Array sessArr;
    for (const auto& s : snap.sessions) {
        Object row;
        row.SetNamedValue(L"id", str(utf8ToWide(s.id)));
        row.SetNamedValue(L"source", str(utf8ToWide(s.source)));
        row.SetNamedValue(L"provider", str(utf8ToWide(s.provider)));
        row.SetNamedValue(L"model", str(utf8ToWide(s.model)));
        row.SetNamedValue(L"workspace", str(utf8ToWide(s.workspace)));
        row.SetNamedValue(L"title", str(utf8ToWide(s.title)));
        row.SetNamedValue(L"stage", str(utf8ToWide(s.stage)));
        row.SetNamedValue(L"status", str(utf8ToWide(ai_session::statusToString(s.status))));
        row.SetNamedValue(L"origin", str(utf8ToWide(ai_session::originToString(s.origin))));
        row.SetNamedValue(L"startedAt", num(static_cast<double>(s.startedAt)));
        row.SetNamedValue(L"updatedAt", num(static_cast<double>(s.updatedAt)));
        row.SetNamedValue(L"elapsedSec", num(static_cast<double>(s.elapsedSec)));
        if (s.progress >= 0.0) row.SetNamedValue(L"progress", num(s.progress));
        row.SetNamedValue(L"inputTokens", num(static_cast<double>(s.inputTokens)));
        row.SetNamedValue(L"outputTokens", num(static_cast<double>(s.outputTokens)));
        row.SetNamedValue(L"acknowledged", flag(s.acknowledged));
        row.SetNamedValue(L"dismissed", flag(s.dismissed));
        if (s.approval.pid > 0) row.SetNamedValue(L"pid", num(static_cast<double>(s.approval.pid)));
        if (s.approval.hwnd > 0) row.SetNamedValue(L"hwnd", num(static_cast<double>(s.approval.hwnd)));
        if (!s.approval.approvalId.empty()) row.SetNamedValue(L"approvalId", str(utf8ToWide(s.approval.approvalId)));
        if (!s.approval.prompt.empty()) row.SetNamedValue(L"approvalPrompt", str(utf8ToWide(s.approval.prompt)));
        if (!s.approval.command.empty()) row.SetNamedValue(L"approvalCommand", str(utf8ToWide(s.approval.command)));
        if (!s.approval.workingDir.empty()) row.SetNamedValue(L"workingDir", str(utf8ToWide(s.approval.workingDir)));
        row.SetNamedValue(L"canFocusWindow", flag(ai_session::canSessionFocusWindow(s)));
        if (s.quota.available) {
            Object qObj;
            qObj.SetNamedValue(L"provider", str(utf8ToWide(s.quota.provider)));
            qObj.SetNamedValue(L"displayName", str(utf8ToWide(s.quota.displayName)));
            if (s.quota.remainingPct >= 0.0) qObj.SetNamedValue(L"remainingPct", num(s.quota.remainingPct));
            if (s.quota.fiveHourPct >= 0.0) qObj.SetNamedValue(L"fiveHour", num(s.quota.fiveHourPct));
            if (s.quota.weeklyPct >= 0.0) qObj.SetNamedValue(L"weekly", num(s.quota.weeklyPct));
            qObj.SetNamedValue(L"detail", str(utf8ToWide(s.quota.detail)));
            row.SetNamedValue(L"quota", qObj);
        }
        sessArr.Append(row);
    }

    Array usageArr;
    for (const auto& pu : snap.providerUsage) {
        Object uObj;
        uObj.SetNamedValue(L"provider", str(utf8ToWide(pu.provider)));
        uObj.SetNamedValue(L"displayName", str(utf8ToWide(pu.displayName)));
        uObj.SetNamedValue(L"activeSessions", num(static_cast<double>(pu.activeSessions)));
        uObj.SetNamedValue(L"totalSessions", num(static_cast<double>(pu.totalSessions)));
        uObj.SetNamedValue(L"inputTokens", num(static_cast<double>(pu.inputTokens)));
        uObj.SetNamedValue(L"outputTokens", num(static_cast<double>(pu.outputTokens)));
        if (pu.quota.available && pu.quota.remainingPct >= 0.0) {
            uObj.SetNamedValue(L"remainingPct", num(pu.quota.remainingPct));
        }
        usageArr.Append(uObj);
    }

    Object summaryObj;
    summaryObj.SetNamedValue(L"activeCount", num(static_cast<double>(snap.activeCount)));
    summaryObj.SetNamedValue(L"awaitingApprovalCount", num(static_cast<double>(snap.awaitingApprovalCount)));
    summaryObj.SetNamedValue(L"unreadCount", num(static_cast<double>(snap.unreadCount)));
    summaryObj.SetNamedValue(L"totalInputTokens", num(static_cast<double>(snap.totalInputTokens)));
    summaryObj.SetNamedValue(L"totalOutputTokens", num(static_cast<double>(snap.totalOutputTokens)));

    Array recentApprArr;
    for (const auto& rec : snap.recentApprovals) {
        Object aObj;
        aObj.SetNamedValue(L"sessionId", str(utf8ToWide(rec.sessionId)));
        aObj.SetNamedValue(L"approvalId", str(utf8ToWide(rec.approvalId)));
        aObj.SetNamedValue(L"decision", str(utf8ToWide(rec.decision)));
        if (!rec.reason.empty()) aObj.SetNamedValue(L"reason", str(utf8ToWide(rec.reason)));
        aObj.SetNamedValue(L"decidedAtMs", num(static_cast<double>(rec.decidedAtMs)));
        if (!rec.decisionFilePath.empty()) {
            aObj.SetNamedValue(L"decisionFile", str(utf8ToWide(rec.decisionFilePath)));
        }
        recentApprArr.Append(aObj);
    }

    auto paths = aiSessionScanPaths();
    Object out;
    out.SetNamedValue(L"settings", settingsObj);
    out.SetNamedValue(L"sessions", sessArr);
    out.SetNamedValue(L"summary", summaryObj);
    out.SetNamedValue(L"quotaLinkage", usageArr);
    out.SetNamedValue(L"recentApprovals", recentApprArr);
    out.SetNamedValue(L"watchPath", str(paths.watchDir.wstring()));
    out.SetNamedValue(L"status", str(!cfg.enabled ? L"未启用" : (snap.activeCount > 0 ? L"追踪中" : L"待命")));
    return out;
}

void Model::loadImAggregatorConfig() {
    auto obj = config.GetNamedObject(L"ImAggregator", Object{});
    im_aggregator::ImAggregatorConfig cfg{};
    cfg.enabled = obj.GetNamedBoolean(L"enabled", true);
    cfg.wechat = obj.GetNamedBoolean(L"wechat", true);
    cfg.qq = obj.GetNamedBoolean(L"qq", true);
    cfg.dingTalkEnabled = obj.HasKey(L"dingTalkEnabled") ? obj.GetNamedBoolean(L"dingTalkEnabled", true)
                                                         : obj.GetNamedBoolean(L"dingtalk", true);
    cfg.feishuEnabled = obj.HasKey(L"feishuEnabled") ? obj.GetNamedBoolean(L"feishuEnabled", true)
                                                     : obj.GetNamedBoolean(L"feishu", true);
    cfg.discord = obj.GetNamedBoolean(L"discord", true);
    cfg.telegram = obj.GetNamedBoolean(L"telegram", true);
    cfg.mergeWindowSeconds = static_cast<int>(std::lround(obj.GetNamedNumber(L"mergeWindowSeconds", 8.0)));
    cfg.privacyMode = obj.GetNamedBoolean(L"privacyMode", false);
    cfg.uiaBodyCapture = obj.GetNamedBoolean(L"uiaBodyCapture", true);
    imAggregator.setConfig(cfg);
    imUiaCapturer.updateConfig(cfg);
}

void Model::loadMultiMonitorAndPluginConfig() {
    if (config.HasKey(L"multiMonitor") && config.Lookup(L"multiMonitor").ValueType() == JsonValueType::Object) {
        const std::string raw = wideToUtf8(Text(config.GetNamedObject(L"multiMonitor").Stringify()));
        multiMonitor.setConfig(multi_monitor::parseConfigJson(raw));
    } else {
        multiMonitor.setConfig(multi_monitor::MultiMonitorConfig{});
    }
    if (config.HasKey(L"plugins") && config.Lookup(L"plugins").ValueType() == JsonValueType::Object) {
        const std::string raw = wideToUtf8(Text(config.GetNamedObject(L"plugins").Stringify()));
        pluginCards.loadSettings(plugin_cards::parseSettingsJson(raw));
    } else {
        pluginCards.loadSettings(plugin_cards::PluginSettingsState{});
    }
    if (!directory.empty()) {
        pluginCards.discoverFromDirectory(directory);
    }
    publishMultiMonitorPlan();
}

void Model::publishMultiMonitorPlan() {
    server.multiMonitorPlan.store(std::make_shared<multi_monitor::MonitorIslandPlan>(multiMonitor.currentPlan()));
}

Object Model::multiMonitorSnapshot() const {
    const std::string json = multi_monitor::serializePlanJson(multiMonitor.currentPlan(), multiMonitor.config());
    Object out{nullptr};
    if (Object::TryParse(utf8ToWide(json), out)) return out;
    return Object{};
}

Object Model::pluginCardsSnapshot() const {
    const std::string json = pluginCards.serializeSnapshotJson(static_cast<std::int64_t>(GetTickCount64()));
    Object out{nullptr};
    if (Object::TryParse(utf8ToWide(json), out)) return out;
    return Object{};
}

bool Model::presentPluginCard(View component, Activity& card) const {
    if (!component.starts_with(L"pcard:")) return false;
    auto rest = component.substr(6);
    auto colon = rest.find(L':');
    if (colon == View::npos) return false;
    const std::string pluginId = wideToUtf8(rest.substr(0, colon));
    const std::string cardId = wideToUtf8(rest.substr(colon + 1));
    const auto* item = pluginCards.findCard(pluginId, cardId);
    if (!item) return false;
    card.id = Text(component);
    card.card = Card::extension;
    card.title = utf8ToWide(item->title);
    card.detail = utf8ToWide(item->subtitle.empty() ? item->badge : item->subtitle);
    card.displayProgress = item->progress >= 0.0 ? static_cast<float>(item->progress) : -1.f;
    card.displayIndeterminate = false;
    card.buttons.clear();
    for (const auto& act : item->actions) {
        card.buttons.push_back({utf8ToWide(act.id), utf8ToWide(act.label), act.enabled});
    }
    return true;
}

void Model::loadCalendarSyncConfig() {
    calendar_sync::CalendarSyncConfig cfg;
    if (!directory.empty()) {
        (void)calendar_sync::loadConfigFromSettingsJson(directory / L"settings.json", cfg);
    }
    cfg.clamp();
    calendarSync.setConfig(cfg);
}

void Model::saveCalendarSyncConfigToObject(Object& target) const {
    const auto& cfg = calendarSync.config();
    Object calObj;
    calObj.SetNamedValue(L"enabled", flag(cfg.enabled));
    calObj.SetNamedValue(L"reminderLeadMinutes", num(static_cast<double>(cfg.reminderLeadMinutes)));
    calObj.SetNamedValue(L"syncIntervalMinutes", num(static_cast<double>(cfg.syncIntervalMinutes)));
    calObj.SetNamedValue(L"todayOnly", flag(cfg.todayOnly));
    calObj.SetNamedValue(L"showTodos", flag(cfg.showTodos));
    calObj.SetNamedValue(L"oneClickJoinEnabled", flag(cfg.oneClickJoinEnabled));
    Array srcArr;
    for (const auto& s : cfg.sources) {
        Object so;
        so.SetNamedValue(L"id", str(utf8ToWide(s.id)));
        so.SetNamedValue(L"name", str(utf8ToWide(s.name)));
        so.SetNamedValue(L"type", str(utf8ToWide(calendar_sync::sourceTypeToString(s.type))));
        so.SetNamedValue(L"url", str(utf8ToWide(s.url)));
        so.SetNamedValue(L"enabled", flag(s.enabled));
        so.SetNamedValue(L"colorHex", str(utf8ToWide(s.colorHex)));
        so.SetNamedValue(L"refreshIntervalMinutes", num(static_cast<double>(s.refreshIntervalMinutes)));
        if (!s.username.empty()) so.SetNamedValue(L"username", str(utf8ToWide(s.username)));
        if (!s.credentialRef.empty()) so.SetNamedValue(L"credentialRef", str(utf8ToWide(s.credentialRef)));
        srcArr.Append(so);
    }
    calObj.SetNamedValue(L"sources", srcArr);
    target.SetNamedValue(L"CalendarSync", calObj);
}

void Model::startCalendarSyncAsync(bool allowNetwork) {
    if (calendarSync.syncing()) return;
    std::vector<calendar_sync::CalendarSource> sources;
    for (const auto& s : calendarSync.config().sources) {
        if (!s.enabled) continue;
        if (!allowNetwork && s.type != calendar_sync::SourceType::LocalIcsFile) continue;
        sources.push_back(s);
    }
    if (sources.empty()) return;

    if (!calendarFetchAdapter) {
        calendarFetchAdapter = std::make_unique<calendar_sync::WinHttpCalendarFetchAdapter>();
    }
    TIME_ZONE_INFORMATION tzi{};
    const DWORD tzRes = GetTimeZoneInformation(&tzi);
    const int tzOffsetSec = -(tzi.Bias + (tzRes == TIME_ZONE_ID_DAYLIGHT ? tzi.DaylightBias : tzi.StandardBias)) * 60;
    const int64_t startUtc =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    auto validators = calendarSync.cacheValidatorsSnapshot();

    calendarSync.setSyncing(true);
    if (calendarSyncWorker.joinable()) calendarSyncWorker.join();
    calendarSyncWorker = std::jthread(
        [this, srcs = std::move(sources), vals = std::move(validators), startUtc, tzOffsetSec](std::stop_token st) {
            auto payloads = calendar_sync::fetchAndParseSourcesConcurrent(
                srcs, vals, *calendarFetchAdapter, startUtc, tzOffsetSec, calendar_sync::kMaxConcurrentFetches, st);
            if (st.stop_requested()) return;
            const int64_t doneUtc =
                std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                    .count();
            {
                std::lock_guard<std::mutex> lock(calendarSyncLock);
                calendarSyncResult.payloads = std::move(payloads);
                calendarSyncResult.completedUtcSec = doneUtc;
                calendarSyncResult.ready = true;
            }
            SetEvent(server.wake.get());
        });
}

bool Model::pollCalendarSync() {
    bool changed = false;
    CalendarSyncJobResult done;
    {
        std::lock_guard<std::mutex> lock(calendarSyncLock);
        if (calendarSyncResult.ready) {
            done = std::move(calendarSyncResult);
            calendarSyncResult = CalendarSyncJobResult{};
        }
    }

    TIME_ZONE_INFORMATION tzi{};
    const DWORD tzRes = GetTimeZoneInformation(&tzi);
    const int tzOffsetSec = -(tzi.Bias + (tzRes == TIME_ZONE_ID_DAYLIGHT ? tzi.DaylightBias : tzi.StandardBias)) * 60;
    const int64_t nowUtc =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();

    if (done.ready) {
        calendarSync.applyFetchedPayloads(std::move(done.payloads),
                                          done.completedUtcSec > 0 ? done.completedUtcSec : nowUtc, tzOffsetSec);
        markStateChanged();
        changed = true;
    }

    const ULONGLONG nowTick = GetTickCount64();
    if (nowTick >= nextCalendarPollTick) {
        const auto snap = calendarSync.buildSnapshot(nowUtc, tzOffsetSec);
        if (snap.activeReminder.has_value()) {
            // Tick countdown every 1s while a pre-meeting reminder is active
            nextCalendarPollTick = nowTick + 1000;
            changed = true;
            const auto& rem = *snap.activeReminder;
            if (lastNotifiedCalendarOccId != rem.occurrenceId) {
                lastNotifiedCalendarOccId = rem.occurrenceId;
                unread_inbox::InboxItemInput in;
                in.source = unread_inbox::InboxSource::System;
                in.appName = "日历提醒";
                in.title = rem.summary;
                in.body = rem.timeRangeText + (rem.meetingPlatform.empty() ? "" : (" · " + rem.meetingPlatform)) +
                          " · 即将开始 (" + rem.countdownText + ")";
                in.dedupeKey = "calendar:" + rem.occurrenceId;
                in.timestampSec = nowUtc;
                in.unread = true;
                (void)unreadInbox.ingest(in, !allowAlerts());
                if (selected != L"calendar:reminder" && !practice.active) {
                    selected = L"calendar:reminder";
                }
            }
        } else {
            nextCalendarPollTick = nowTick + 10000;
        }
        if (calendarSync.shouldSync(nowUtc)) {
            startCalendarSyncAsync(server.media && !testPipe());
        }
    }
    return changed;
}

bool Model::presentCalendarCard(View component, Activity& card) const {
    if (component != L"calendar:reminder") return false;
    const int64_t nowUtc =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    TIME_ZONE_INFORMATION tzi{};
    const DWORD tzRes = GetTimeZoneInformation(&tzi);
    const int tzOffsetSec = -(tzi.Bias + (tzRes == TIME_ZONE_ID_DAYLIGHT ? tzi.DaylightBias : tzi.StandardBias)) * 60;
    const auto snap = calendarSync.buildSnapshot(nowUtc, tzOffsetSec);
    if (!snap.activeReminder.has_value()) return false;

    const auto& rem = *snap.activeReminder;
    card.id = L"calendar:reminder";
    card.card = Card::extension;
    card.displayIcon = L"calendar_today";
    card.title = utf8ToWide(rem.summary);
    card.value = utf8ToWide(rem.countdownText);
    std::string detail = rem.timeRangeText;
    if (!rem.meetingPlatform.empty()) {
        detail += " · " + rem.meetingPlatform;
    } else if (!rem.location.empty()) {
        detail += " · " + rem.location;
    }
    card.detail = utf8ToWide(detail);
    const int64_t leadSec = std::max<int64_t>(60, static_cast<int64_t>(calendarSync.config().reminderLeadMinutes) * 60);
    card.displayProgress =
        std::clamp(1.0f - static_cast<float>(rem.secondsUntilStart) / static_cast<float>(leadSec), 0.0f, 1.0f);
    card.displayIndeterminate = false;
    card.buttons.clear();
    if (calendarSync.config().oneClickJoinEnabled && calendar_sync::isSafeMeetingUrl(rem.meetingUrl)) {
        card.buttons.push_back({L"calendar/join", i18n::tr("island.model.calendar.joinNow", L"立即入会"), true});
    }
    card.buttons.push_back({L"calendar/snooze", i18n::tr("island.model.calendar.snooze5m", L"5 分钟后提醒"), true});
    card.buttons.push_back({L"calendar/dismiss", i18n::tr("island.model.calendar.dismiss", L"知道了"), true});
    return true;
}

Object Model::calendarSyncSnapshot() const {
    const int64_t nowUtc =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    TIME_ZONE_INFORMATION tzi{};
    const DWORD tzRes = GetTimeZoneInformation(&tzi);
    const int tzOffsetSec = -(tzi.Bias + (tzRes == TIME_ZONE_ID_DAYLIGHT ? tzi.DaylightBias : tzi.StandardBias)) * 60;
    const auto snap = calendarSync.buildSnapshot(nowUtc, tzOffsetSec);

    Object out;
    out.SetNamedValue(L"enabled", flag(snap.config.enabled));
    out.SetNamedValue(L"reminderLeadMinutes", num(static_cast<double>(snap.config.reminderLeadMinutes)));
    out.SetNamedValue(L"syncIntervalMinutes", num(static_cast<double>(snap.config.syncIntervalMinutes)));
    out.SetNamedValue(L"todayOnly", flag(snap.config.todayOnly));
    out.SetNamedValue(L"showTodos", flag(snap.config.showTodos));
    out.SetNamedValue(L"oneClickJoinEnabled", flag(snap.config.oneClickJoinEnabled));
    out.SetNamedValue(L"lastGlobalSyncTime", num(static_cast<double>(snap.lastGlobalSyncTime)));
    out.SetNamedValue(L"syncing", flag(snap.syncing));
    out.SetNamedValue(L"enabledSourceCount", num(static_cast<double>(snap.enabledSourceCount)));
    out.SetNamedValue(L"totalEventCount", num(static_cast<double>(snap.totalEventCount)));
    out.SetNamedValue(L"pendingTodoCount", num(static_cast<double>(snap.pendingTodoCount)));

    Array sourcesArr;
    for (const auto& s : snap.config.sources) {
        Object so;
        so.SetNamedValue(L"id", str(utf8ToWide(s.id)));
        so.SetNamedValue(L"name", str(utf8ToWide(s.name)));
        so.SetNamedValue(L"type", str(utf8ToWide(calendar_sync::sourceTypeToString(s.type))));
        so.SetNamedValue(L"url", str(utf8ToWide(s.url)));
        so.SetNamedValue(L"enabled", flag(s.enabled));
        so.SetNamedValue(L"colorHex", str(utf8ToWide(s.colorHex)));
        so.SetNamedValue(L"refreshIntervalMinutes", num(static_cast<double>(s.refreshIntervalMinutes)));
        so.SetNamedValue(L"username", str(utf8ToWide(s.username)));
        so.SetNamedValue(L"credentialRef", str(utf8ToWide(s.credentialRef)));
        so.SetNamedValue(L"lastSyncTime", num(static_cast<double>(s.lastSyncTime)));
        so.SetNamedValue(L"lastError", str(utf8ToWide(s.lastError)));
        so.SetNamedValue(L"eventCount", num(static_cast<double>(s.eventCount)));
        so.SetNamedValue(L"todoCount", num(static_cast<double>(s.todoCount)));
        sourcesArr.Append(so);
    }
    out.SetNamedValue(L"sources", sourcesArr);

    if (snap.activeReminder.has_value()) {
        const auto& r = *snap.activeReminder;
        Object ro;
        ro.SetNamedValue(L"uid", str(utf8ToWide(r.uid)));
        ro.SetNamedValue(L"occurrenceId", str(utf8ToWide(r.occurrenceId)));
        ro.SetNamedValue(L"sourceId", str(utf8ToWide(r.sourceId)));
        ro.SetNamedValue(L"sourceName", str(utf8ToWide(r.sourceName)));
        ro.SetNamedValue(L"colorHex", str(utf8ToWide(r.colorHex)));
        ro.SetNamedValue(L"summary", str(utf8ToWide(r.summary)));
        ro.SetNamedValue(L"location", str(utf8ToWide(r.location)));
        ro.SetNamedValue(L"meetingUrl", str(utf8ToWide(r.meetingUrl)));
        ro.SetNamedValue(L"meetingPlatform", str(utf8ToWide(r.meetingPlatform)));
        ro.SetNamedValue(L"startUtcSec", num(static_cast<double>(r.startUtcSec)));
        ro.SetNamedValue(L"endUtcSec", num(static_cast<double>(r.endUtcSec)));
        ro.SetNamedValue(L"secondsUntilStart", num(static_cast<double>(r.secondsUntilStart)));
        ro.SetNamedValue(L"countdownText", str(utf8ToWide(r.countdownText)));
        ro.SetNamedValue(L"timeRangeText", str(utf8ToWide(r.timeRangeText)));
        out.SetNamedValue(L"activeReminder", ro);
    } else {
        out.SetNamedValue(L"activeReminder", nil());
    }

    Array eventsArr;
    for (size_t i = 0; i < snap.upcomingEvents.size() && i < 12; ++i) {
        const auto& ev = snap.upcomingEvents[i];
        Object eo;
        eo.SetNamedValue(L"uid", str(utf8ToWide(ev.uid)));
        eo.SetNamedValue(L"occurrenceId", str(utf8ToWide(ev.occurrenceId)));
        eo.SetNamedValue(L"sourceId", str(utf8ToWide(ev.sourceId)));
        eo.SetNamedValue(L"sourceName", str(utf8ToWide(ev.sourceName)));
        eo.SetNamedValue(L"colorHex", str(utf8ToWide(ev.colorHex)));
        eo.SetNamedValue(L"summary", str(utf8ToWide(ev.summary)));
        eo.SetNamedValue(L"location", str(utf8ToWide(ev.location)));
        eo.SetNamedValue(L"meetingUrl", str(utf8ToWide(ev.meetingUrl)));
        eo.SetNamedValue(L"meetingPlatform", str(utf8ToWide(ev.meetingPlatform)));
        eo.SetNamedValue(L"startUtcSec", num(static_cast<double>(ev.startUtcSec)));
        eo.SetNamedValue(L"endUtcSec", num(static_cast<double>(ev.endUtcSec)));
        eo.SetNamedValue(L"allDay", flag(ev.allDay));
        eo.SetNamedValue(L"timeRangeText",
                         str(utf8ToWide(calendar_sync::formatLocalHm(ev.startUtcSec, tzOffsetSec) + " - " +
                                        calendar_sync::formatLocalHm(ev.endUtcSec, tzOffsetSec))));
        eventsArr.Append(eo);
    }
    out.SetNamedValue(L"upcomingEvents", eventsArr);

    Array todosArr;
    for (size_t i = 0; i < snap.pendingTodos.size() && i < 12; ++i) {
        const auto& td = snap.pendingTodos[i];
        Object to;
        to.SetNamedValue(L"uid", str(utf8ToWide(td.uid)));
        to.SetNamedValue(L"sourceId", str(utf8ToWide(td.sourceId)));
        to.SetNamedValue(L"sourceName", str(utf8ToWide(td.sourceName)));
        to.SetNamedValue(L"summary", str(utf8ToWide(td.summary)));
        to.SetNamedValue(L"status", str(utf8ToWide(td.status)));
        to.SetNamedValue(L"dueUtcSec", num(static_cast<double>(td.dueUtcSec)));
        to.SetNamedValue(L"hasDue", flag(td.hasDue));
        to.SetNamedValue(L"completed", flag(td.completed));
        to.SetNamedValue(L"priority", num(static_cast<double>(td.priority)));
        todosArr.Append(to);
    }
    out.SetNamedValue(L"pendingTodos", todosArr);
    return out;
}

bool Model::reloadSettingsFromDisk() {
    Object next = defaults();
    if (!directory.empty()) {
        try {
            auto file = directory / L"settings.json";
            if (std::filesystem::exists(file)) {
                auto stored = Object::Parse(readJson(file));
                bool needsPersist = false;
                loadAndNormalizeSettings(stored, next, needsPersist);
                if (needsPersist) {
                    try {
                        saveJson(file, next);
                    } catch (...) {}
                }
            }
        } catch (...) {
            error = L"settings.json 重新加载失败，已保留当前运行时配置";
            return false;
        }
    }

    config = next;
    invalidSettings = false;
    error.clear();
    i18n::setLanguage(i18n::wideToUtf8(field(config, L"Language", L"auto")));
    localizeBuiltinWorkflows(config);
    server.mediaPolicy.store(policyOf(config));

    struct HotkeySpec {
        HotkeySlot slot;
        const wchar_t* settingKey;
        const char* labelKey;
        const wchar_t* fallbackLabel;
    };
    static constexpr HotkeySpec kHotkeySpecs[] = {
        {HotkeySlot::quickReminder, L"QuickReminderHotkey", "island.model.hotkey.quickReminder", L"快速提醒快捷键"},
        {HotkeySlot::islandExpand, L"IslandExpandHotkey", "island.model.hotkey.islandExpand", L"展开/收起灵动岛快捷键"},
        {HotkeySlot::islandToggleVisible, L"IslandToggleVisibleHotkey", "island.model.hotkey.islandToggleVisible",
         L"显示/隐藏灵动岛快捷键"},
        {HotkeySlot::islandCycle, L"IslandCycleHotkey", "island.model.hotkey.islandCycle", L"切换岛面活动快捷键"},
    };
    if (server.media && !testPipe()) {
        for (const auto& spec : kHotkeySpecs) {
            try {
                binding.change(spec.slot, Shortcut::parse(field(config, spec.settingKey)));
            } catch (const wchar_t* message) {
                error = i18n::tr(spec.labelKey, spec.fallbackLabel) + L"：" + message;
            }
        }
        try {
            binding.change(HotkeySlot::clipboard, Shortcut::parse(field(config, L"ClipboardHotkey", L"Ctrl+Shift+V")));
            clipboardHotkeyError.clear();
        } catch (const wchar_t* message) {
            clipboardHotkeyError = message;
        }
    }
    applyClipboardPolicy();
    loadShelf();
    refreshWidgetSources();
    loadAiSessionConfig();
    loadImAggregatorConfig();
    loadUnreadInboxConfig();
    unreadInbox.syncFromImAggregator(imAggregator);
    loadCalendarSyncConfig();
    loadMultiMonitorAndPluginConfig();
    refreshDisplays();
    hydrationDate = field(config, L"WaterDate");
    hydrationDrankMl = static_cast<int>(config.GetNamedNumber(L"WaterMl", 0));

    const auto nowTick = GetTickCount64();
    resolveCenterFrontend(nowTick, true);
    resolveSettingsDark(nowTick, true);
    telemetry.updateConfig(buildTelemetryConfig());
    telemetry.requestImmediateMetrics();
    markSettingsChanged();
    markWidgetsChanged();
    if (window) PostMessageW(window, Settings::changed, 0, 0);
    return true;
}

Object Model::imAggregatorSnapshot() const {
    const auto snap = imAggregator.buildSnapshot();
    const auto& cfg = snap.config;

    Object settingsObj;
    settingsObj.SetNamedValue(L"enabled", flag(cfg.enabled));
    settingsObj.SetNamedValue(L"wechat", flag(cfg.wechat));
    settingsObj.SetNamedValue(L"qq", flag(cfg.qq));
    settingsObj.SetNamedValue(L"dingTalkEnabled", flag(cfg.dingTalkEnabled));
    settingsObj.SetNamedValue(L"feishuEnabled", flag(cfg.feishuEnabled));
    settingsObj.SetNamedValue(L"discord", flag(cfg.discord));
    settingsObj.SetNamedValue(L"telegram", flag(cfg.telegram));
    settingsObj.SetNamedValue(L"mergeWindowSeconds", num(static_cast<double>(cfg.mergeWindowSeconds)));
    settingsObj.SetNamedValue(L"privacyMode", flag(cfg.privacyMode));
    settingsObj.SetNamedValue(L"uiaBodyCapture", flag(cfg.uiaBodyCapture));

    Array convArr;
    for (const auto& c : snap.conversations) {
        Object row;
        row.SetNamedValue(L"id", str(utf8ToWide(c.id)));
        row.SetNamedValue(L"source", str(utf8ToWide(c.sourceKey)));
        row.SetNamedValue(L"sourceLabel", str(utf8ToWide(c.sourceLabel)));
        row.SetNamedValue(L"conversation", str(utf8ToWide(c.conversation)));
        row.SetNamedValue(L"preview", str(utf8ToWide(c.latestPreview)));
        row.SetNamedValue(L"displayPreview", str(utf8ToWide(c.displayPreview)));
        row.SetNamedValue(L"unreadCount", num(static_cast<double>(c.unreadCount)));
        row.SetNamedValue(L"burstMergedCount", num(static_cast<double>(c.burstMergedCount)));
        row.SetNamedValue(L"latestTimestampSec", num(static_cast<double>(c.latestTimestampSec)));
        if (c.pid > 0) row.SetNamedValue(L"pid", num(static_cast<double>(c.pid)));
        if (c.hwnd > 0) row.SetNamedValue(L"hwnd", num(static_cast<double>(c.hwnd)));
        convArr.Append(row);
    }

    Object summaryObj;
    summaryObj.SetNamedValue(L"totalUnread", num(static_cast<double>(snap.totalUnread)));
    summaryObj.SetNamedValue(L"unreadConversations", num(static_cast<double>(snap.unreadConversationCount)));
    summaryObj.SetNamedValue(L"wechatUnread", num(static_cast<double>(snap.wechatUnread)));
    summaryObj.SetNamedValue(L"qqUnread", num(static_cast<double>(snap.qqUnread)));
    summaryObj.SetNamedValue(L"dingTalkUnread", num(static_cast<double>(snap.dingTalkUnread)));
    summaryObj.SetNamedValue(L"feishuUnread", num(static_cast<double>(snap.feishuUnread)));
    summaryObj.SetNamedValue(L"discordUnread", num(static_cast<double>(snap.discordUnread)));
    summaryObj.SetNamedValue(L"telegramUnread", num(static_cast<double>(snap.telegramUnread)));
    summaryObj.SetNamedValue(L"privacyMode", flag(snap.privacyMode));

    Object out;
    out.SetNamedValue(L"settings", settingsObj);
    out.SetNamedValue(L"summary", summaryObj);
    out.SetNamedValue(L"conversations", convArr);
    out.SetNamedValue(L"status", str(!cfg.enabled ? L"未启用" : (snap.totalUnread > 0 ? L"有未读" : L"监听中")));
    return out;
}

bool Model::pollAiSessions(ULONGLONG now, bool force) {
    if (!aiSessions.config().enabled) return false;
    bool changed = false;
    if (force) {
        aiSessionWorker.requestRefresh();
    }
    if (auto batch = aiSessionWorker.takePendingBatch()) {
        changed |= aiSessions.applyScanBatch(std::move(*batch));
        nextAiSessionScan = now + 1500;
    } else if (now >= nextAiSessionScan) {
        nextAiSessionScan = now + 1500;
        const auto nowUnixSec =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        changed |= aiSessions.pruneExpired(nowUnixSec);
    }
    auto transitions = aiSessions.drainTransitions();
    if (!transitions.empty()) {
        changed = true;
        const bool allow = allowAlerts();
        const bool alertPausedNow = server.alertPaused.load(std::memory_order_acquire);
        const auto timing = timingConfig();
        for (const auto& ev : transitions) {
            Activity alertCard;
            alertCard.card = Card::notice;
            alertCard.id = L"aiSession:" + utf8ToWide(ev.sessionId);
            alertCard.title = utf8ToWide(ev.title.empty() ? ev.source : ev.title);
            alertCard.value = utf8ToWide(ai_session::statusLabelZh(ev.currentStatus));
            alertCard.detail = utf8ToWide(ev.stage.empty() ? ev.source : ev.stage);
            track(L"aiSession", alertCard, true);
            if (allow && !noticeTimer.active()) {
                notice = alertCard;
                noticeKind = L"aiSession";
                noticeTimer.start(now, ev.currentStatus == ai_session::SessionStatus::AwaitingApproval ? 7000 : 4500,
                                  timing, alertPausedNow);
            }
        }
    }
    if (changed) {
        markStateChanged();
    }
    return changed;
}

DWORD Model::delay() const {
    const bool activeCountdown = (noticeTimer.active() && noticeTimer.autoDismissEnabled() && !noticeTimer.paused()) ||
                                 (extensionFeedbackTimer.active() && extensionFeedbackTimer.autoDismissEnabled() &&
                                  !extensionFeedbackTimer.paused());
    return std::min<DWORD>(sounds.active() ? 50 : running || activeCountdown ? 100 : 1000, notifications.delay());
}

void Model::tick() {
    pollShelfTransfer();
    if (shelfStore.config().ttlMinutes > 0 && !shelfStore.empty()) {
        const uint64_t nowUnixSec = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count());
        if (shelfStore.pruneExpired(nowUnixSec) > 0) {
            if (shelfStore.config().persistOnExit) saveShelf();
            markStateChanged();
            publish(false);
        }
    }
    auto tickTime = GetTickCount64();
    const bool aiSessionsChanged = pollAiSessions(tickTime, false);
    const bool calendarChanged = pollCalendarSync();
    const bool alertPausedNow = server.alertPaused.load(std::memory_order_acquire);
    const bool feedbackExpired = extensionFeedbackTimer.tick(tickTime, alertPausedNow);
    if (feedbackExpired) extensionFeedback.clear();
    bool transientFeedbackCleared = false;
    if (shelfStatusUntil > 0 && tickTime >= shelfStatusUntil && !shelfStore.status().busy) {
        shelfStore.setTransferStatus({});
        shelfStatusUntil = 0;
        transientFeedbackCleared = true;
    }
    if (clipboardFeedbackUntil > 0 && tickTime >= clipboardFeedbackUntil) {
        clipboardFeedback.clear();
        clipboardFeedbackUntil = 0;
        transientFeedbackCleared = true;
    }

    telemetry.updateConfig(buildTelemetryConfig());
    auto telemetryEvents = telemetry.drainEvents();
    bool extensionsChanged = extensions.expireDisplays(tickTime);
    if (pluginCards.expireCards(static_cast<std::int64_t>(tickTime)) > 0) {
        extensionsChanged = true;
    }
    if (!telemetryEvents.pluginUpdates.empty()) {
        extensionsChanged |= extensions.applyPollResults(telemetryEvents.pluginUpdates);
    }
    if (extensionsChanged || feedbackExpired || transientFeedbackCleared || aiSessionsChanged || calendarChanged) {
        publish(false);
        SetEvent(server.wake.get());
    }

    bool allow = allowAlerts();
    sounds.poll(allow);
    auto now = GetTickCount64();
    auto elapsed = now - lastTick;
    double focused = running ? focus.focused(static_cast<double>(elapsed)) : 0;
    std::vector<Activity> transitions;
    bool phase = running && focus.advance(static_cast<double>(elapsed), &transitions);
    dirtyTimers |= running;
    lastTick = now;
    bool minute = tasks.refresh();
    bool changed = phase;
    ULONGLONG awake{};
    QueryUnbiasedInterruptTime(&awake);
    awake /= 10000;
    stats.sample(tasks.today, elapsed, awake, server.locked, focused);
    bool production = server.media && !testPipe();
    if (production && !updateChecked && config.GetNamedBoolean(L"AutoCheckUpdatesEnabled", true)) {
        updateChecked = true;
        updater.checkAsync(field(config, L"UpdateChannel", L"stable"),
                           field(config, L"UpdateSource", i18n::defaultUpdateSource()));
    }
    if (weather.poll(now, production)) changed = true;
    for (auto& [city, source] : otherCities)
        if (source.poll(now, production)) changed = true;

    if (auto snap = telemetry.snapshot(); snap && snap->generation != telemetryGeneration) {
        telemetryGeneration = snap->generation;
        metrics = snap->metrics;
        batteries = snap->batteries;
        micState = snap->microphone;
        touchpadState = snap->touchpad;
        deviceMonitoring = snap->deviceMonitoring;
        changed = true;
    }
    for (auto& alert : telemetryEvents.deviceAlerts) {
        if (deviceAlerts.size() >= 8) deviceAlerts.pop_front();
        deviceAlerts.push_back(std::move(alert));
    }
    if (!allow) deviceAlerts.clear();

    if (selected == L"resident" && now >= residentSwitchAt) {
        ++residentSlot;
        residentSwitchAt = now + 5000;
        changed = true;
    }
    if (practice.active && (server.locked || now >= practice.until)) {
        stopPractice();
    }
    if (now >= nextPrune) {
        notifications.prune(
            static_cast<unsigned>(std::clamp(config.GetNamedNumber(L"NotificationHistoryDays"), 1., 30.)));
        nextPrune = now + 3600000;
    }
    const bool canPollNotifications = enabled && !server.manual && !server.locked &&
                                      !config.GetNamedBoolean(L"PauseNotifications") &&
                                      config.GetNamedBoolean(L"NotificationsEnabled");
    if (canPollNotifications && production)
        notifications.poll(config, now);
    else
        notifications.stop();
    const auto nowImUnixSec =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    if (auto uiaMsgs = imUiaCapturer.drainMessages(); !uiaMsgs.empty() && imAggregator.config().enabled) {
        const bool recordHistory = config.GetNamedBoolean(L"NotificationHistoryEnabled");
        const auto uiaTiming = timingConfig();
        for (const auto& uiaMsg : uiaMsgs) {
            const auto imRes = imAggregator.ingest(uiaMsg);
            if (!imRes.accepted) continue;
            markStateChanged();
            changed = true;
            Activity uiaCard;
            uiaCard.card = Card::notice;
            uiaCard.id = utf8ToWide(imRes.conversationId);
            uiaCard.title = utf8ToWide(uiaMsg.appName + " · " + uiaMsg.conversation);
            uiaCard.detail = utf8ToWide(imRes.displayPreview);
            uiaCard.value = tasks.now;
            if (allow && !phase && !noticeTimer.active() && imRes.shouldPopup) {
                notice = std::move(uiaCard);
                noticeKind = L"notice";
                noticeTimer.start(now, 5000, uiaTiming, alertPausedNow);
                activeNoticeInteracted = false;
                activeNoticeHistoryId.clear();
                track(L"notice", notice, true);
                activeNoticeDeliverySeq = presenting;
            } else if (recordHistory) {
                notifications.record(L"notice", uiaCard, tasks, true);
            }
        }
    }
    if (server.fullscreen && !allow && !notifications.queue.empty()) {
        const bool recordHistory = config.GetNamedBoolean(L"NotificationHistoryEnabled");
        while (!notifications.queue.empty()) {
            auto suppressed = std::move(notifications.queue.front());
            notifications.queue.pop_front();
            if (imAggregator.config().enabled) {
                im_aggregator::ImMessageInput imIn{};
                imIn.appId = wideToUtf8(suppressed.id);
                imIn.appName = wideToUtf8(suppressed.title);
                imIn.title = wideToUtf8(suppressed.title);
                imIn.body = wideToUtf8(suppressed.detail);
                imIn.timestampSec = nowImUnixSec;
                const auto imRes = imAggregator.ingest(imIn);
                if (imRes.accepted && imAggregator.config().privacyMode) {
                    suppressed.detail = utf8ToWide(imRes.displayPreview);
                }
            }
            suppressed.value = tasks.now;
            if (recordHistory) notifications.record(L"notice", suppressed, tasks, true);
            changed = true;
        }
    }
    if (allow && !noticeTimer.active() && !transitions.empty()) {
        auto found =
            std::ranges::find_if(transitions, [&](const auto& item) { return selected == L"timer:" + item.id; });
        const auto& card = found == transitions.end() ? transitions.front() : *found;
        selected = L"timer:" + card.id;
        track(L"timer", card);
    }
    if (minute && tasks.today != automation.date) {
        automation.resetDay(tasks.today);
    }
    if (!allow) automation.alerts.clear();
    try {
        if (production && !server.locked)
            automation.poll(tasks, awake, config.GetNamedBoolean(L"AppEntryRemindersEnabled"),
                            config.GetNamedBoolean(L"AppUsageRemindersEnabled"), allow);
        else if (automation.monitoring)
            automation.stop();
    } catch (...) {
        error = L"应用提醒写入失败";
    }
    const auto timing = timingConfig();
    if (allow && !phase && !noticeTimer.active() && !automation.alerts.empty()) {
        notice = std::move(automation.alerts.front());
        automation.alerts.pop_front();
        noticeKind = L"rule";
        track(L"automation", notice);
        noticeTimer.start(now, 6500, timing, alertPausedNow);
        changed = true;
    }
    if (allow && !phase && !noticeTimer.active() && !deviceAlerts.empty()) {
        notice = std::move(deviceAlerts.front());
        deviceAlerts.pop_front();
        noticeKind = L"device";
        noticeTimer.start(now, 3000, timing, alertPausedNow);
        track(L"device", notice);
        changed = true;
    }
    if (allow && !phase && !noticeTimer.active() && !notifications.queue.empty()) {
        auto incoming = std::move(notifications.queue.front());
        notifications.queue.pop_front();
        bool suppressPopup = false;
        if (imAggregator.config().enabled) {
            im_aggregator::ImMessageInput imIn{};
            imIn.appId = wideToUtf8(incoming.id);
            imIn.appName = wideToUtf8(incoming.title);
            imIn.title = wideToUtf8(incoming.title);
            imIn.body = wideToUtf8(incoming.detail);
            imIn.timestampSec = nowImUnixSec;
            const auto imRes = imAggregator.ingest(imIn);
            if (imRes.accepted) {
                if (imAggregator.config().privacyMode) {
                    incoming.detail = utf8ToWide(imRes.displayPreview);
                }
                if (!imRes.shouldPopup) {
                    suppressPopup = true;
                }
            }
        }
        incoming.value = tasks.now;
        if (suppressPopup) {
            if (config.GetNamedBoolean(L"NotificationHistoryEnabled")) {
                notifications.record(L"notice", incoming, tasks, true);
            }
            markStateChanged();
            changed = true;
        } else {
            notice = std::move(incoming);
            noticeKind = L"notice";
            noticeTimer.start(now, 5000, timing, alertPausedNow);
            activeNoticeInteracted = false;
            activeNoticeHistoryId.clear();
            track(L"notice", notice, true);
            activeNoticeDeliverySeq = presenting;
            changed = true;
        }
    }
    if (!telemetryEvents.systemEvents.empty()) {
        const auto& ev = telemetryEvents.systemEvents.back();
        if (!ev.hint.empty()) {
            const bool isMic = ev.hint == L"mic";
            const bool activeState = isMic ? ev.microphone.value_or(false) : ev.touchpad.value_or(false);
            notice = Activity{};
            notice.card = Card::notice;
            notice.title = isMic ? i18n::tr("island.model.system.mic", L"麦克风")
                                 : i18n::tr("island.model.system.touchpad", L"触控板");
            notice.running = activeState;
            notice.value = isMic ? (activeState ? i18n::tr("island.model.system.muted", L"已静音")
                                                : i18n::tr("island.model.system.notMuted", L"未静音"))
                                 : (activeState ? i18n::tr("island.model.system.enabled", L"已开启")
                                                : i18n::tr("island.model.system.disabled", L"已关闭"));
            notice.detail = i18n::tr("island.card.notice.systemStatus", L"系统状态");
            noticeKind = L"osdPreview";
            noticeTimer.start(now, 2500, timing, alertPausedNow);
            changed = true;
        }
    }
    if (phase || now - checkpoint >= 30000) {
        checkpoint = now;
        try {
            flushPeriodic();
        } catch (...) {
            error = L"活动数据写入失败";
        }
    }
    if (now >= nextReminder && config.GetNamedBoolean(L"TodoRemindersEnabled") && allow && !phase &&
        !noticeTimer.active()) {
        nextReminder = now + 10000;
        try {
            auto due = tasks.poll();
            if (!due.empty()) {
                preferred = due;
                Activity reminder;
                if (tasks.present(reminder, due)) track(L"todo", reminder);
                if (config.GetNamedBoolean(L"TodoIslandEnabled")) {
                    selected = L"todos";
                    server.tier = 2;
                } else {
                    tasks.present(notice, due);
                    noticeKind = L"todo";
                    noticeTimer.start(now, 8000, timing, alertPausedNow);
                }
                changed = true;
            }
        } catch (...) {
            error = L"待办提醒写入失败";
        }
    }
    const bool noticeExpired = noticeTimer.tick(now, alertPausedNow);
    if (noticeExpired) noticeKind.clear();
    if (changed || minute || noticeExpired || (running && now - lastPaint >= 1000)) {
        lastPaint = now;
        publish(changed);
        if (running || phase) SetEvent(server.wake.get());
    }
    refreshStateRevision();
}
} // namespace island
