#include "model.h"
#include "workbench_audio_win32.h"
#include "dotisle_version.h"
#include "utf8_util.h"
#include "ai_quota_catalog.h"
#include "ai_session_http_security.h"
#include "ai_session_routing.h"
#include "crash_dump_and_log_core.h"
#include "notification_lifecycle_core.h"
#include "telemetry_policy.h"
#include "fullscreen_guard.h"
#include "config_backup.h"
#include "ai_hook_install.h"
#include "pipe_framing.h"
#include "pe_and_int_guard.h"
#include "settings_merge.h"
#include "hotkey_engine.h"
#include "launch_target_security.h"
#include "usb_system_win32.h"
#include <shellapi.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include "renderer.h"
#include "media.h"
#include "media_fallback.h"
#include "displays.h"
#include "multi_monitor.h"
#include "multimonitor_runtime_core.h"
#include "sources.h"
#include "activation.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <memory>

namespace island {
static void mergeJsonObjectDeep(const Object& existing, const Object& incoming, int depth = 0) {
    if (depth >= settings_merge::kMaxSettingsMergeDepth) return;
    for (const auto& kv : incoming) {
        const auto key = kv.Key();
        const auto val = kv.Value();
        auto cur = existing.TryLookup(key);
        if (cur && cur.ValueType() == JsonValueType::Object &&
            val && val.ValueType() == JsonValueType::Object) {
            mergeJsonObjectDeep(cur.GetObject(), val.GetObject(), depth + 1);
        } else {
            existing.SetNamedValue(key, val);
        }
    }
}

static std::wstring mapProcessToAgentProvider(std::wstring_view exeName) {
    std::wstring lower;
    lower.reserve(exeName.size());
    for (wchar_t ch : exeName) lower.push_back(static_cast<wchar_t>(towlower(ch)));
    if (lower == L"antigravity.exe" || lower == L"agy.exe") return L"antigravity";
    if (lower == L"cursor.exe") return L"cursor";
    if (lower == L"codex.exe") return L"codex";
    if (lower == L"claude.exe") return L"claude";
    if (lower == L"opencode.exe") return L"opencode";
    if (lower == L"qoder.exe" || lower == L"qodercli.exe") return L"qoder";
    if (lower == L"trae.exe" || lower == L"trae cn.exe") return L"trae";
    if (lower == L"codebuddy.exe") return L"codebuddy";
    return {};
}

static bool isLocalAgentProvider(std::wstring_view provider) {
    return provider == L"antigravity" || provider == L"cursor" ||
           provider == L"codex" || provider == L"claude";
}

static Text probeForegroundAgent() {
    if (HWND fg = GetForegroundWindow()) {
        DWORD fgPid = 0;
        GetWindowThreadProcessId(fg, &fgPid);
        if (fgPid != 0) {
            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, fgPid);
            if (hProc) {
                Text found;
                wchar_t fullPath[MAX_PATH * 2]{};
                DWORD len = ARRAYSIZE(fullPath);
                if (QueryFullProcessImageNameW(hProc, 0, fullPath, &len) && len > 0) {
                    std::wstring_view pathView(fullPath, len);
                    const auto slash = pathView.find_last_of(L"\\/");
                    const std::wstring_view base = (slash == std::wstring_view::npos) ? pathView : pathView.substr(slash + 1);
                    found = mapProcessToAgentProvider(base);
                }
                CloseHandle(hProc);
                return found;
            }
        }
    }
    return {};
}

static void probeActiveAgents(Text& fgOut, std::vector<Text>& runningOut, bool takeProcessSnapshot) {
    fgOut = probeForegroundAgent();
    if (takeProcessSnapshot) {
        runningOut.clear();
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe{};
            pe.dwSize = sizeof(pe);
            if (Process32FirstW(snap, &pe)) {
                do {
                    auto prov = mapProcessToAgentProvider(pe.szExeFile);
                    if (!prov.empty() && std::ranges::find(runningOut, prov) == runningOut.end()) {
                        runningOut.push_back(std::move(prov));
                    }
                } while (Process32NextW(snap, &pe));
            }
            CloseHandle(snap);
        }
    }
    if (!fgOut.empty() && std::ranges::find(runningOut, fgOut) == runningOut.end()) {
        runningOut.push_back(fgOut);
    }
    std::sort(runningOut.begin(), runningOut.end());
}

static std::optional<uint32_t> extractArtworkSeedRgb(const Artwork& art) noexcept {
    const std::size_t pxCount = static_cast<std::size_t>(Artwork::side) * Artwork::side;
    if (art.pixels.size() < pxCount * 4u || pxCount == 0u) return std::nullopt;
    uint64_t rSum = 0, gSum = 0, bSum = 0, count = 0;
    for (std::size_t i = 0; i < pxCount; i += 4u) {
        const std::size_t off = i * 4u;
        const uint8_t b = art.pixels[off + 0];
        const uint8_t g = art.pixels[off + 1];
        const uint8_t r = art.pixels[off + 2];
        const uint8_t a = art.pixels[off + 3];
        if (a < 32u) continue;
        rSum += r;
        gSum += g;
        bSum += b;
        ++count;
    }
    if (count == 0u) return std::nullopt;
    const uint32_t rAvg = static_cast<uint32_t>(rSum / count);
    const uint32_t gAvg = static_cast<uint32_t>(gSum / count);
    const uint32_t bAvg = static_cast<uint32_t>(bSum / count);
    return (rAvg << 16u) | (gAvg << 8u) | bAvg;
}

static Object moduleManagementToJson(const module_mgmt::ModuleManagementState& st) {
    Object obj;
    obj.SetNamedValue(L"phase", str(winrt::to_hstring(st.phase)));
    obj.SetNamedValue(L"message", str(winrt::to_hstring(st.message)));
    obj.SetNamedValue(L"stagedId", str(winrt::to_hstring(st.stagedId)));
    obj.SetNamedValue(L"stagedIsRollback", flag(st.stagedIsRollback));
    Array items;
    for (const auto& item : st.items) {
        Object row;
        row.SetNamedValue(L"id", str(winrt::to_hstring(item.id)));
        row.SetNamedValue(L"file", str(winrt::to_hstring(item.fileName)));
        row.SetNamedValue(L"version", str(winrt::to_hstring(item.version)));
        row.SetNamedValue(L"present", flag(item.present));
        row.SetNamedValue(L"standaloneDll", flag(item.standaloneDll));
        row.SetNamedValue(L"staged", flag(item.staged));
        row.SetNamedValue(L"rollbackAvailable", flag(item.rollbackAvailable));
        items.Append(row);
    }
    obj.SetNamedValue(L"items", items);
    return obj;
}

static Object moduleVersionsToJson(const module_mgmt::ModuleManagementState& st) {
    Object obj;
    for (const auto& item : st.items) {
        obj.SetNamedValue(winrt::to_hstring(item.id), str(winrt::to_hstring(item.version)));
    }
    return obj;
}

static Path currentModuleAppDir() {
    wchar_t exePath[32768]{};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
    if (len == 0 || len >= ARRAYSIZE(exePath)) return {};
    return Path(exePath).parent_path();
}

static bool saveCoverPreviewPng(const Artwork& art, const Path& target) {
    if (art.pixels.size() < static_cast<size_t>(Artwork::side) * Artwork::side * 4) return false;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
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
    if (FAILED(frame->WritePixels(Artwork::side, Artwork::side * 4, static_cast<UINT>(art.pixels.size()), const_cast<BYTE*>(art.pixels.data())))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
}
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
    if (auto allowedVal = config.TryLookup(L"AllowedSources"); allowedVal && allowedVal.ValueType()==JsonValueType::Array) {
        auto allowed = allowedVal.GetArray();
        Array ignored;
        for (auto id : {L"Netease",L"QQMusic",L"Kugou",L"Kuwo",L"Spotify",L"Foobar2000",L"MusicBee",L"AIMP",L"Browser"}) {
            bool found = false;
            for (auto player : allowed) {
                if (player && player.ValueType()==JsonValueType::String && !_wcsicmp(player.GetString().c_str(),id)) {
                    found = true;
                    break;
                }
            }
            if (!found) ignored.Append(str(id));
        }
        config.SetNamedValue(L"IgnoredSources",ignored);
        config.Remove(L"AllowedSources");
        config.SetNamedValue(L"PlayerFilterVersion",num(2));
    }
    for (auto key : {L"SelectedSources",L"IgnoredSources",L"LocalFolders"}) {
        auto rawVal = config.TryLookup(key);
        Array sanitized;
        if (rawVal && rawVal.ValueType()==JsonValueType::Array) {
            const bool folders = View(key)==L"LocalFolders";
            const size_t limit = folders ? 32767 : View(key)==L"SelectedSources" ? 64 : 256;
            for (auto entry : rawVal.GetArray()) {
                if (sanitized.Size() >= 32) break;
                if (!entry || entry.ValueType()!=JsonValueType::String) continue;
                try {
                    auto item = clean(Text(entry.GetString()), limit);
                    if (item.empty() || item.size()>limit) continue;
                    if (folders) {
                        Path path(item);
                        if (!(path.is_absolute() && path.root_name().native().size()==2 && item[1]==L':' && item.find(L':',2)==Text::npos)) continue;
                    }
                    bool seen = false;
                    for (auto existing : sanitized) {
                        if (!_wcsicmp(existing.GetString().c_str(), item.c_str())) { seen = true; break; }
                    }
                    if (!seen) sanitized.Append(str(item));
                } catch (...) { continue; }
            }
        }
        config.SetNamedValue(key, sanitized);
    }
}

static std::shared_ptr<const MediaPolicy> policyOf(const Object& config) {
    auto policy = std::make_shared<MediaPolicy>();
    auto readBool = [&](View key, bool fallback) {
        auto v = config.TryLookup(key);
        return (v && v.ValueType()==JsonValueType::Boolean) ? v.GetBoolean() : fallback;
    };
    policy->enabled = readBool(L"MediaEnabled", true);
    policy->browser = readBool(L"BrowserMediaEnabled", false);
    policy->selectedOnly = field(config,L"PlayerResponseMode")==L"Selected";
    policy->onlineLyrics = readBool(L"OnlineSongInfo", true);
    {
        auto rawPort = field(config, L"NeteaseCdpPort", L"9223");
        int parsedPort = 9223;
        try {
            if (!rawPort.empty()) {
                size_t consumed = 0;
                int v = std::stoi(rawPort, &consumed);
                if (consumed == rawPort.size()) parsedPort = v;
            }
        } catch (...) {
            parsedPort = 9223;
        }
        policy->neteaseCdpPort = (parsedPort >= 1 && parsedPort <= 65535)
            ? static_cast<uint16_t>(parsedPort)
            : uint16_t{9223};
    }
    auto copyStrings = [&](View key, std::vector<Text>& out) {
        auto v = config.TryLookup(key);
        if (!v || v.ValueType()!=JsonValueType::Array) return;
        for (auto entry : v.GetArray()) {
            if (entry && entry.ValueType()==JsonValueType::String) {
                out.emplace_back(entry.GetString());
            }
        }
    };
    copyStrings(L"SelectedSources", policy->selected);
    copyStrings(L"IgnoredSources", policy->ignored);
    copyStrings(L"LocalFolders", policy->folders);
    return policy;
}

static im::ImConfig imConfigFromSettings(const Object& config) {
    im::ImConfig cfg;
    auto readBool = [](const Object& obj, std::wstring_view key, bool fallback) {
        auto v = obj.TryLookup(key);
        return (v && v.ValueType() == JsonValueType::Boolean) ? v.GetBoolean() : fallback;
    };
    auto readInt = [](const Object& obj, std::wstring_view key, int fallback) {
        auto v = obj.TryLookup(key);
        if (v && v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber())) {
            return static_cast<int>(std::lround(v.GetNumber()));
        }
        return fallback;
    };
    cfg.wechat = readBool(config, L"WeChatMessageHintsEnabled", cfg.wechat);
    cfg.wecom = readBool(config, L"WeComMessageHintsEnabled", cfg.wecom);
    cfg.feishu = readBool(config, L"FeishuMessageHintsEnabled", cfg.feishu);
    cfg.dingtalk = readBool(config, L"DingTalkMessageHintsEnabled", cfg.dingtalk);
    if (auto raw = config.TryLookup(L"ImAggregator"); raw && raw.ValueType() == JsonValueType::Object) {
        auto o = raw.GetObject();
        cfg.enabled = readBool(o, L"enabled", cfg.enabled);
        cfg.uiaReadBody = readBool(o, L"uiaReadBody", cfg.uiaReadBody);
        cfg.wechat = readBool(o, L"wechat", cfg.wechat);
        cfg.qq = readBool(o, L"qq", cfg.qq);
        cfg.discord = readBool(o, L"discord", cfg.discord);
        cfg.telegram = readBool(o, L"telegram", cfg.telegram);
        cfg.dingtalk = readBool(o, L"dingtalk", cfg.dingtalk);
        cfg.feishu = readBool(o, L"feishu", cfg.feishu);
        cfg.wecom = readBool(o, L"wecom", cfg.wecom);
        cfg.dedupeWindowSeconds = readInt(o, L"dedupeWindowSeconds", cfg.dedupeWindowSeconds);
        cfg.uiaTimeoutMs = readInt(o, L"uiaTimeoutMs", cfg.uiaTimeoutMs);
        cfg.uiaThrottleMs = readInt(o, L"uiaThrottleMs", cfg.uiaThrottleMs);
        cfg.maxConversations = readInt(o, L"maxConversations", cfg.maxConversations);
    }
    cfg.normalize();
    return cfg;
}

static Object imConfigToJson(const im::ImConfig& cfg) {
    Object o;
    o.SetNamedValue(L"enabled", flag(cfg.enabled));
    o.SetNamedValue(L"uiaReadBody", flag(cfg.uiaReadBody));
    o.SetNamedValue(L"wechat", flag(cfg.wechat));
    o.SetNamedValue(L"qq", flag(cfg.qq));
    o.SetNamedValue(L"discord", flag(cfg.discord));
    o.SetNamedValue(L"telegram", flag(cfg.telegram));
    o.SetNamedValue(L"dingtalk", flag(cfg.dingtalk));
    o.SetNamedValue(L"feishu", flag(cfg.feishu));
    o.SetNamedValue(L"wecom", flag(cfg.wecom));
    o.SetNamedValue(L"dedupeWindowSeconds", num(cfg.dedupeWindowSeconds));
    o.SetNamedValue(L"uiaTimeoutMs", num(cfg.uiaTimeoutMs));
    o.SetNamedValue(L"uiaThrottleMs", num(cfg.uiaThrottleMs));
    o.SetNamedValue(L"maxConversations", num(cfg.maxConversations));
    return o;
}

static Object imSnapshotToJson(const im::ImSnapshot& snap) {
    Object o;
    o.SetNamedValue(L"settings", imConfigToJson(snap.config));
    o.SetNamedValue(L"totalUnread", num(snap.totalUnread));
    o.SetNamedValue(L"uiaStatus", str(im::uiaStatusKey(snap.uiaLastStatus)));
    o.SetNamedValue(L"uiaReason", str(snap.uiaLastReason));
    Array list;
    for (const auto& c : snap.conversations) {
        Object item;
        item.SetNamedValue(L"id", str(c.id));
        item.SetNamedValue(L"platform", str(c.platformKey));
        item.SetNamedValue(L"platformName", str(c.platformName));
        item.SetNamedValue(L"sender", str(c.sender));
        item.SetNamedValue(L"body", str(c.body));
        item.SetNamedValue(L"bodySource", str(im::bodySourceKey(c.bodySource)));
        item.SetNamedValue(L"uiaStatus", str(im::uiaStatusKey(c.uiaStatus)));
        item.SetNamedValue(L"uiaReason", str(c.uiaReason));
        item.SetNamedValue(L"unreadCount", num(c.unreadCount));
        item.SetNamedValue(L"timestampMs", num(static_cast<double>(c.lastTimestampMs)));
        item.SetNamedValue(L"appId", str(c.appId));
        item.SetNamedValue(L"canFocus", flag(c.canFocus));
        list.Append(item);
    }
    o.SetNamedValue(L"conversations", list);
    return o;
}

static multi_monitor::Config parseMultiMonitorConfigSafe(const Object& raw) {
    multi_monitor::Config cfg;
    if (!raw) return cfg;
    if (auto v = raw.TryLookup(L"enabled"); v && v.ValueType() == JsonValueType::Boolean) {
        cfg.enabled = v.GetBoolean();
    }
    cfg.routingMode = multi_monitor::routingModeFromString(field(raw, L"routingMode", L"Mirror"));
    if (auto v = raw.TryLookup(L"perMonitorFullscreenHide"); v && v.ValueType() == JsonValueType::Boolean) {
        cfg.perMonitorFullscreenHide = v.GetBoolean();
    }
    if (auto arr = raw.TryLookup(L"enabledDisplays"); arr && arr.ValueType() == JsonValueType::Array) {
        for (auto item : arr.GetArray()) {
            if (item.ValueType() == JsonValueType::String) {
                cfg.enabledDisplays.emplace_back(item.GetString());
            }
        }
    }
    return multi_monitor::sanitizeConfig(cfg);
}

static Object normalizeMultiMonitorJson(const Object& raw) {
    const auto cfg = parseMultiMonitorConfigSafe(raw);
    Object out;
    out.SetNamedValue(L"enabled", flag(cfg.enabled));
    out.SetNamedValue(L"routingMode", str(multi_monitor::routingModeToString(cfg.routingMode)));
    out.SetNamedValue(L"perMonitorFullscreenHide", flag(cfg.perMonitorFullscreenHide));
    Array list;
    for (const auto& id : cfg.enabledDisplays) list.Append(str(id));
    out.SetNamedValue(L"enabledDisplays", list);
    return out;
}

static plugin_cards::Config parsePluginCardsConfigSafe(const Object& raw, bool strict) {
    plugin_cards::Config cfg;
    if (!raw) return cfg;
    if (auto v = raw.TryLookup(L"enabled"); v) {
        if (strict) require(v.ValueType() == JsonValueType::Boolean, L"插件卡片启用状态无效");
        if (v.ValueType() == JsonValueType::Boolean) cfg.enabled = v.GetBoolean();
    }
    auto rawDir = winrt::to_string(field(raw, L"directory", L""));
    if (strict) {
        require(plugin_cards::isSafeDirectoryPath(rawDir), L"插件卡片目录路径不安全");
    }
    cfg.directory = rawDir;
    if (auto v = raw.TryLookup(L"maxCards"); v) {
        if (strict) require(v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber()), L"插件卡片数量上限无效");
        if (v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber())) {
            cfg.maxCards = static_cast<int>(std::lround(std::clamp(v.GetNumber(), 1.0, 100.0)));
        }
    }
    if (auto v = raw.TryLookup(L"refreshIntervalMs"); v) {
        if (strict) require(v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber()), L"插件卡片刷新间隔无效");
        if (v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber())) {
            cfg.refreshIntervalMs = static_cast<int>(std::lround(std::clamp(v.GetNumber(), 500.0, 60000.0)));
        }
    }
    return plugin_cards::sanitizeConfig(cfg);
}

static Object normalizePluginCardsJson(const Object& raw, bool strict) {
    const auto cfg = parsePluginCardsConfigSafe(raw, strict);
    Object out;
    out.SetNamedValue(L"enabled", flag(cfg.enabled));
    out.SetNamedValue(L"directory", JsonValue::CreateStringValue(winrt::to_hstring(cfg.directory)));
    out.SetNamedValue(L"maxCards", num(static_cast<double>(cfg.maxCards)));
    out.SetNamedValue(L"refreshIntervalMs", num(static_cast<double>(cfg.refreshIntervalMs)));
    return out;
}

static Object pluginCardsSnapshotObject(const plugin_cards::Registry& registry) {
    const auto& cfg = registry.config();
    const auto& res = registry.lastResult();
    Object out;
    out.SetNamedValue(L"enabled", flag(cfg.enabled));
    out.SetNamedValue(L"directory", JsonValue::CreateStringValue(winrt::to_hstring(plugin_cards::pathToUtf8(registry.activeRoot()))));
    out.SetNamedValue(L"maxCards", num(static_cast<double>(cfg.maxCards)));
    out.SetNamedValue(L"refreshIntervalMs", num(static_cast<double>(cfg.refreshIntervalMs)));
    out.SetNamedValue(L"discoveredPlugins", num(static_cast<double>(res.discoveredPlugins)));
    out.SetNamedValue(L"validPlugins", num(static_cast<double>(res.validPlugins)));
    out.SetNamedValue(L"rejectedPlugins", num(static_cast<double>(res.rejectedPlugins)));
    Array cards;
    for (const auto& c : res.cards) {
        Object row;
        row.SetNamedValue(L"pluginId", JsonValue::CreateStringValue(winrt::to_hstring(c.pluginId)));
        row.SetNamedValue(L"pluginName", JsonValue::CreateStringValue(winrt::to_hstring(c.pluginName)));
        row.SetNamedValue(L"version", JsonValue::CreateStringValue(winrt::to_hstring(c.version)));
        row.SetNamedValue(L"title", JsonValue::CreateStringValue(winrt::to_hstring(c.title)));
        row.SetNamedValue(L"subtitle", JsonValue::CreateStringValue(winrt::to_hstring(c.subtitle)));
        row.SetNamedValue(L"value", JsonValue::CreateStringValue(winrt::to_hstring(c.value)));
        row.SetNamedValue(L"detail", JsonValue::CreateStringValue(winrt::to_hstring(c.detail)));
        row.SetNamedValue(L"accentColor", JsonValue::CreateStringValue(winrt::to_hstring(c.accentColor)));
        row.SetNamedValue(L"icon", JsonValue::CreateStringValue(winrt::to_hstring(c.icon)));
        if (c.progress.has_value()) row.SetNamedValue(L"progress", num(*c.progress));
        Array lines;
        for (const auto& line : c.lines) lines.Append(JsonValue::CreateStringValue(winrt::to_hstring(line)));
        row.SetNamedValue(L"lines", lines);
        cards.Append(row);
    }
    out.SetNamedValue(L"cards", cards);
    Array diags;
    for (const auto& d : res.diagnostics) {
        Object row;
        row.SetNamedValue(L"pluginId", JsonValue::CreateStringValue(winrt::to_hstring(d.pluginId)));
        row.SetNamedValue(L"code", JsonValue::CreateStringValue(winrt::to_hstring(d.code)));
        row.SetNamedValue(L"message", JsonValue::CreateStringValue(winrt::to_hstring(d.message)));
        diags.Append(row);
    }
    out.SetNamedValue(L"diagnostics", diags);
    return out;
}

static Text utf8ToWidePlugin(const std::string& s) {
    return island::utf8::utf8ToWide(s);
}

static bool presentPluginCard(const plugin_cards::Registry& registry, View component, Activity& card) {
    if (!registry.config().enabled || !component.starts_with(L"plugincard:")) return false;
    const auto targetId = winrt::to_string(component.substr(11));
    if (targetId.empty()) return false;
    for (const auto& item : registry.lastResult().cards) {
        if (item.pluginId != targetId) continue;
        card.card = Card::extension;
        card.id = Text(component);
        const std::string& resolvedTitle = item.title.empty() ? item.pluginName : item.title;
        card.title = utf8ToWidePlugin(resolvedTitle);
        card.value = utf8ToWidePlugin(item.value);
        const std::string& resolvedDetail = !item.detail.empty() ? item.detail : item.subtitle;
        card.detail = utf8ToWidePlugin(resolvedDetail);
        // 显式清空上一个活动的扩展字段，杜绝按钮/链接/进度残留
        card.buttons.clear();
        card.displayLink.clear();
        card.displayIcon = item.icon.empty() ? Text{} : (L"builtin:" + utf8ToWidePlugin(item.icon));
        card.displayProgress = item.progress.has_value()
            ? static_cast<float>(std::clamp(*item.progress, 0.0, 1.0))
            : -1.f;
        card.displayIndeterminate = false;
        card.blocks.clear();
        if (!item.value.empty() && item.lines.empty()) {
            card.blocks.push_back({L"text", card.value, utf8ToWidePlugin(item.subtitle), 0.f});
        }
        for (const auto& line : item.lines) {
            if (card.blocks.size() >= plugin_cards::kMaxLinesPerCard) break;
            card.blocks.push_back({L"text", utf8ToWidePlugin(line), L"", 0.f});
        }
        return true;
    }
    return false;
}

static Object defaults() {
    auto result = Object::Parse(winrt::to_hstring(settings_merge::canonicalCoreDefaultsJson()));
    result.SetNamedValue(L"MusicCustomLayout",defaultLayout());
    Sounds::defaults(result);
    return result;
}

static void loadNormalizedSettingsFromFile(const Path& file, Object& outConfig) {
    auto rawWide = readJson(file);
    auto rawUtf8 = winrt::to_string(rawWide);
    backup::JsonValue storedJson;
    require(backup::parseJsonStrict(rawUtf8, storedJson) && storedJson.isObject(),
            L"settings.json 格式无效");
    auto normalizedJson = settings_merge::normalizeSettingsJsonValue(storedJson, false);
    auto next = Object::Parse(winrt::to_hstring(backup::serializeCanonicalJson(normalizedJson)));

    Object soundDefaults;
    Sounds::defaults(soundDefaults);
    for (auto pair : soundDefaults) {
        auto existing = next.TryLookup(pair.Key());
        if (!existing || existing.ValueType() != pair.Value().ValueType()) {
            next.SetNamedValue(pair.Key(), pair.Value());
        }
    }
    auto stored = Object::Parse(rawWide);
    try { Sounds::migrate(next, stored); } catch (...) {}
    try { migrateMedia(next); } catch (...) {}
    try { validateLayout(next.GetNamedObject(L"MusicCustomLayout")); }
    catch (...) { next.SetNamedValue(L"MusicCustomLayout", defaultLayout()); }
    // 5.6.2 升级兼容：若旧 settings.json 缺少 ImAggregator 或其非有效对象，自动结合旧 *MessageHintsEnabled 布尔键补全默认值
    const auto& storedObj = storedJson.asObject();
    const auto imIt = storedObj.find("ImAggregator");
    if (imIt == storedObj.end() || !imIt->second.isObject()) {
        next.Remove(L"ImAggregator");
    }
    next.SetNamedValue(L"ImAggregator", imConfigToJson(imConfigFromSettings(next)));
    auto mmRaw = next.TryLookup(L"MultiMonitor");
    next.SetNamedValue(L"MultiMonitor", normalizeMultiMonitorJson(mmRaw && mmRaw.ValueType() == JsonValueType::Object ? mmRaw.GetObject() : Object{}));
    auto pcRaw = next.TryLookup(L"PluginCards");
    next.SetNamedValue(L"PluginCards", normalizePluginCardsJson(pcRaw && pcRaw.ValueType() == JsonValueType::Object ? pcRaw.GetObject() : Object{}, false));
    outConfig = next;
}

static std::string wideToUtf8Model(std::wstring_view w) {
    return island::utf8::wideToUtf8(w);
}

static std::wstring utf8ToWideModel(std::string_view s) {
    return island::utf8::utf8ToWide(s);
}

static int64_t unixNowModel() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

static calendar::CalendarConfig calendarConfigFromJson(const Object& config) {
    calendar::CalendarConfig cfg;
    auto rawVal = config.TryLookup(L"CalendarSync");
    if (!rawVal || rawVal.ValueType() != JsonValueType::Object) return cfg;
    auto obj = rawVal.GetObject();
    if (auto v = obj.TryLookup(L"enabled"); v && v.ValueType() == JsonValueType::Boolean) {
        cfg.enabled = v.GetBoolean();
    }
    if (auto v = obj.TryLookup(L"refreshMinutes"); v && v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber())) {
        cfg.refreshMinutes = static_cast<int>(std::lround(v.GetNumber()));
    }
    if (auto v = obj.TryLookup(L"leadMinutes"); v && v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber())) {
        cfg.leadMinutes = static_cast<int>(std::lround(v.GetNumber()));
    }
    cfg.clamp();
    return cfg;
}

static std::vector<calendar::CalendarSource> calendarSourcesFromJson(const Object& config, const Path& dataDir, bool checkCredentials = false) {
    std::vector<calendar::CalendarSource> out;
    auto rawArr = config.TryLookup(L"CalendarSources");
    if (!rawArr || rawArr.ValueType() != JsonValueType::Array) return out;
    auto arr = rawArr.GetArray();
    for (unsigned i = 0; i < arr.Size() && out.size() < calendar::kMaxCalendarSources; ++i) {
        if (arr.GetAt(i).ValueType() != JsonValueType::Object) continue;
        auto o = arr.GetObjectAt(i);
        calendar::CalendarSource src;
        src.id = wideToUtf8Model(field(o, L"id"));
        src.name = wideToUtf8Model(field(o, L"name"));
        src.url = wideToUtf8Model(field(o, L"url"));
        auto kind = calendar::parseSourceKind(wideToUtf8Model(field(o, L"kind", L"ics")));
        if (!calendar::isValidSourceId(src.id) || src.name.empty() || !kind) continue;
        if (*kind == calendar::SourceKind::LocalFile) {
            if (!calendar::validateLocalIcsPath(src.url)) continue;
        } else {
            src.url = calendar::normalizeCalendarUrl(src.url);
            if (!calendar::validateCalendarUrl(src.url)) continue;
        }
        src.kind = *kind;
        src.username = wideToUtf8Model(field(o, L"username"));
        auto enVal = o.TryLookup(L"enabled");
        src.enabled = (!enVal || enVal.ValueType() != JsonValueType::Boolean) ? true : enVal.GetBoolean();
        src.hasCredential = checkCredentials && calendar::hasCalendarCredentialDpapi(dataDir, src.id);
        out.push_back(std::move(src));
    }
    return out;
}

static Object calendarCountdownToJson(const calendar::CalendarCountdown& cd) {
    Object o;
    o.SetNamedValue(L"uid", str(utf8ToWideModel(cd.uid)));
    o.SetNamedValue(L"sourceId", str(utf8ToWideModel(cd.sourceId)));
    o.SetNamedValue(L"sourceName", str(utf8ToWideModel(cd.sourceName)));
    o.SetNamedValue(L"summary", str(utf8ToWideModel(cd.summary)));
    o.SetNamedValue(L"location", str(utf8ToWideModel(cd.location)));
    o.SetNamedValue(L"meetingUrl", str(utf8ToWideModel(cd.meetingUrl)));
    o.SetNamedValue(L"startSec", num(static_cast<double>(cd.startSec)));
    o.SetNamedValue(L"endSec", num(static_cast<double>(cd.endSec)));
    o.SetNamedValue(L"allDay", flag(cd.allDay));
    o.SetNamedValue(L"ongoing", flag(cd.ongoing));
    o.SetNamedValue(L"remainingSec", num(static_cast<double>(cd.remainingSec)));
    o.SetNamedValue(L"countdown", str(utf8ToWideModel(calendar::formatCountdownCompact(cd))));
    o.SetNamedValue(L"timeRange", str(utf8ToWideModel(calendar::formatTimeRange(cd.startSec, cd.endSec, cd.allDay))));
    o.SetNamedValue(L"progress", num(static_cast<double>(cd.progress)));
    return o;
}

static Object calendarSnapshotJson(
    const calendar::CalendarSyncMonitor& monitor,
    const Object& config,
    const Path& dataDir,
    const std::vector<calendar::CalendarSource>* cachedSources = nullptr) {
    auto cfg = calendarConfigFromJson(config);
    std::vector<calendar::CalendarSource> ownedSources;
    const auto& sources = cachedSources
        ? *cachedSources
        : (ownedSources = calendarSourcesFromJson(config, dataDir, true));
    auto snap = monitor.snapshot(cfg, unixNowModel());

    Object root;
    Object cfgObj;
    cfgObj.SetNamedValue(L"enabled", flag(cfg.enabled));
    cfgObj.SetNamedValue(L"refreshMinutes", num(cfg.refreshMinutes));
    cfgObj.SetNamedValue(L"leadMinutes", num(cfg.leadMinutes));
    root.SetNamedValue(L"settings", cfgObj);

    Array srcArr;
    for (const auto& s : sources) {
        Object so;
        so.SetNamedValue(L"id", str(utf8ToWideModel(s.id)));
        so.SetNamedValue(L"name", str(utf8ToWideModel(s.name)));
        so.SetNamedValue(L"url", str(utf8ToWideModel(s.url)));
        so.SetNamedValue(L"kind", str(utf8ToWideModel(calendar::sourceKindToString(s.kind))));
        so.SetNamedValue(L"username", str(utf8ToWideModel(s.username)));
        so.SetNamedValue(L"enabled", flag(s.enabled));
        so.SetNamedValue(L"hasCredential", flag(s.hasCredential));
        srcArr.Append(so);
    }
    root.SetNamedValue(L"sources", srcArr);

    Array stArr;
    for (const auto& st : snap.statuses) {
        Object sto;
        sto.SetNamedValue(L"id", str(utf8ToWideModel(st.id)));
        sto.SetNamedValue(L"name", str(utf8ToWideModel(st.name)));
        sto.SetNamedValue(L"kind", str(utf8ToWideModel(calendar::sourceKindToString(st.kind))));
        sto.SetNamedValue(L"enabled", flag(st.enabled));
        sto.SetNamedValue(L"ok", flag(st.ok));
        sto.SetNamedValue(L"eventCount", num(static_cast<double>(st.eventCount)));
        sto.SetNamedValue(L"lastSyncSec", num(static_cast<double>(st.lastSyncSec)));
        sto.SetNamedValue(L"error", str(utf8ToWideModel(st.error)));
        stArr.Append(sto);
    }
    root.SetNamedValue(L"statuses", stArr);
    root.SetNamedValue(L"pending", flag(snap.pending));
    root.SetNamedValue(L"lastSyncSec", num(static_cast<double>(snap.lastSyncSec)));
    root.SetNamedValue(L"lastError", str(utf8ToWideModel(snap.lastError)));
    if (snap.activeEvent) root.SetNamedValue(L"activeEvent", calendarCountdownToJson(*snap.activeEvent));
    else root.SetNamedValue(L"activeEvent", nil());

    Array upArr;
    for (const auto& ev : snap.upcomingEvents) {
        upArr.Append(calendarCountdownToJson(ev));
    }
    root.SetNamedValue(L"upcomingEvents", upArr);
    return root;
}

static ai_session::Config aiSessionConfigFrom(const Object& config, bool defaultEnabled = true) {
    ai_session::Config cfg;
    // 生产环境默认开启 AI 编码会话实时进度追踪（Claude Code / Codex / Antigravity / Cursor / Gemini），
    // 用户在控制中心显式关闭时立即尊重关闭；测试管道传入 defaultEnabled=false 保持隔离。
    cfg.enabled = defaultEnabled;
    cfg.antigravity = true;
    cfg.cursor = true;
    auto rawVal = config.TryLookup(L"AiSessionMonitor");
    if (!rawVal || rawVal.ValueType() != JsonValueType::Object) return cfg;
    auto obj = rawVal.GetObject();
    auto readBool = [&](const wchar_t* k, bool def) {
        auto v = obj.TryLookup(k);
        return (v && v.ValueType() == JsonValueType::Boolean) ? v.GetBoolean() : def;
    };
    cfg.enabled = readBool(L"enabled", defaultEnabled);
    cfg.claude = readBool(L"claude", true);
    cfg.codex = readBool(L"codex", true);
    cfg.gemini = readBool(L"gemini", true);
    cfg.antigravity = readBool(L"antigravity", true);
    cfg.cursor = readBool(L"cursor", true);
    auto readNum = [&](const wchar_t* k, double def) {
        auto v = obj.TryLookup(k);
        return (v && v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber())) ? v.GetNumber() : def;
    };
    cfg.activeWindowSec = pe_int_guard::clampDoubleToInt<int64_t>(readNum(L"activeWindowSec", 600.0), 30, 3600, 600);
    auto hasStaleThreshold = obj.TryLookup(L"staleThresholdSec");
    double staleDef = (hasStaleThreshold && hasStaleThreshold.ValueType() == JsonValueType::Number &&
                       std::isfinite(hasStaleThreshold.GetNumber()))
                          ? hasStaleThreshold.GetNumber()
                          : static_cast<double>(cfg.activeWindowSec);
    cfg.staleThresholdSec = pe_int_guard::clampDoubleToInt<int64_t>(staleDef, 30, 3600, cfg.activeWindowSec);
    cfg.staleRetentionSec = std::max<int64_t>(
        cfg.staleThresholdSec,
        pe_int_guard::clampDoubleToInt<int64_t>(readNum(L"staleRetentionSec", 1800.0), 60, 7200, 1800));
    cfg.approvalTimeoutSec = pe_int_guard::clampDoubleToInt<int64_t>(readNum(L"approvalTimeoutSec", 300.0), 5, 3600, 300);
    cfg.allowApproval = readBool(L"allowApproval", true);
    cfg.jumpToWindow = readBool(L"jumpToWindow", true);
    return cfg;
}

static Object aiSessionsToJson(const ai_session::AiSessionTracker& tracker) {
    auto cfg = tracker.config();
    auto listSnapshot = tracker.sessions();
    Object s;
    s.SetNamedValue(L"enabled", flag(cfg.enabled));
    s.SetNamedValue(L"claude", flag(cfg.claude));
    s.SetNamedValue(L"codex", flag(cfg.codex));
    s.SetNamedValue(L"gemini", flag(cfg.gemini));
    s.SetNamedValue(L"activeWindowSec", num(static_cast<double>(cfg.activeWindowSec)));
    s.SetNamedValue(L"staleThresholdSec", num(static_cast<double>(cfg.staleThresholdSec)));
    s.SetNamedValue(L"staleRetentionSec", num(static_cast<double>(cfg.staleRetentionSec)));
    s.SetNamedValue(L"approvalTimeoutSec", num(static_cast<double>(cfg.approvalTimeoutSec)));
    s.SetNamedValue(L"allowApproval", flag(cfg.allowApproval));
    s.SetNamedValue(L"jumpToWindow", flag(cfg.jumpToWindow));

    Array list;
    unsigned pendingApprovals = 0;
    for (const auto& item : listSnapshot) {
        Object row;
        row.SetNamedValue(L"id", str(winrt::to_hstring(item.id)));
        row.SetNamedValue(L"agent", str(winrt::to_hstring(item.agentId)));
        row.SetNamedValue(L"name", str(winrt::to_hstring(item.displayName)));
        row.SetNamedValue(L"project", str(winrt::to_hstring(item.project)));
        row.SetNamedValue(L"status", str(winrt::to_hstring(item.statusText)));
        row.SetNamedValue(L"promptKind", str(winrt::to_hstring(ai_session::promptKindString(item.promptKind))));
        row.SetNamedValue(L"hookWaiting", flag(item.hookWaiting));
        if (!item.pendingToken.empty()) row.SetNamedValue(L"pendingToken", str(winrt::to_hstring(item.pendingToken)));
        row.SetNamedValue(L"pendingCount", num(static_cast<double>(item.pendingCount)));
        row.SetNamedValue(L"currentTool", str(winrt::to_hstring(item.currentTool)));
        row.SetNamedValue(L"approvalId", str(winrt::to_hstring(item.approvalId)));
        row.SetNamedValue(L"approvalPrompt", str(winrt::to_hstring(item.approvalPrompt)));
        if (!item.questionHeader.empty()) row.SetNamedValue(L"questionHeader", str(winrt::to_hstring(item.questionHeader)));
        if (!item.questionText.empty()) row.SetNamedValue(L"questionText", str(winrt::to_hstring(item.questionText)));
        if (!item.options.empty()) {
            Array opts;
            for (const auto& opt : item.options) {
                Object o;
                o.SetNamedValue(L"label", str(winrt::to_hstring(opt.label)));
                if (!opt.description.empty()) o.SetNamedValue(L"description", str(winrt::to_hstring(opt.description)));
                opts.Append(o);
            }
            row.SetNamedValue(L"options", opts);
        }
        row.SetNamedValue(L"pid", num(static_cast<double>(item.pid)));
        row.SetNamedValue(L"lastActivitySec", num(static_cast<double>(item.lastActivitySec)));
        row.SetNamedValue(L"stale", flag(item.stale));
        bool waiting = item.status == ai_session::SessionStatus::WaitingApproval;
        if (waiting) ++pendingApprovals;
        row.SetNamedValue(L"canApprove", flag(cfg.allowApproval && waiting));
        row.SetNamedValue(L"canFocus", flag(cfg.jumpToWindow));
        if (!item.lastFeedback.empty()) {
            row.SetNamedValue(L"lastFeedback", str(winrt::to_hstring(item.lastFeedback)));
        }
        list.Append(row);
    }

    // 检测各主流 Agent 本地 Hook 配置文件是否已接入点屿本地 Hook 端点（19876）
    auto hasHookInFile = [](const std::filesystem::path& p) -> bool {
        std::error_code ec;
        if (p.empty() || !std::filesystem::is_regular_file(p, ec)) return false;
        std::ifstream f(p, std::ios::binary);
        std::string raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        return raw.find("127.0.0.1:19876") != std::string::npos || raw.find("DotIsle.AgentHook") != std::string::npos;
    };
    Object hookStatus;
    wchar_t upBuf[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"USERPROFILE", upBuf, ARRAYSIZE(upBuf)) > 0) {
        std::filesystem::path home(upBuf);
        hookStatus.SetNamedValue(L"claude", flag(hasHookInFile(home / L".claude" / L"settings.json")));
        hookStatus.SetNamedValue(L"cursor", flag(hasHookInFile(home / L".cursor" / L"hooks.json")));
        hookStatus.SetNamedValue(L"gemini", flag(hasHookInFile(home / L".gemini" / L"settings.json")));
    }

    Object out;
    out.SetNamedValue(L"settings", s);
    out.SetNamedValue(L"sessions", list);
    out.SetNamedValue(L"hookStatus", hookStatus);
    out.SetNamedValue(L"activeCount", num(static_cast<double>(listSnapshot.size())));
    out.SetNamedValue(L"pendingApprovals", num(static_cast<double>(pendingApprovals)));
    out.SetNamedValue(L"httpHookPort", num(static_cast<double>(tracker.httpHookPort())));
    return out;
}

static std::optional<uint16_t> resolveHttpHookPort(bool isTestPipe) {
    if (!isTestPipe) {
        return uint16_t{19876};
    }
    const auto portEnv = environment(L"DOTISLE_TEST_HTTP_HOOK_PORT");
    if (portEnv.empty()) {
        return std::nullopt;
    }
    try {
        size_t pos = 0;
        const unsigned long parsed = std::stoul(portEnv, &pos, 10);
        if (pos == portEnv.size() && parsed <= 65535UL) {
            return static_cast<uint16_t>(parsed);
        }
    } catch (...) {
    }
    return std::nullopt;
}

static bool presentAiSessionCard(const ai_session::AiSessionTracker& tracker, View component, Activity& next) {
    if (!component.starts_with(L"ai_session:")) return false;
    const auto cfg = tracker.config();
    if (!cfg.enabled) return false;
    auto sid = winrt::to_string(component.substr(11));
    auto found = tracker.findSession(sid);
    if (!found) return false;

    const auto& s = *found;
    next.card = Card::extension;
    next.id = Text(component);
    Text title = Text(winrt::to_hstring(s.displayName));
    if (!s.project.empty()) title += L" · " + Text(winrt::to_hstring(s.project));
    next.title = title;

    bool waiting = s.status == ai_session::SessionStatus::WaitingApproval;
    bool isQuestion = waiting && s.promptKind == ai_session::PromptKind::Question;
    if (isQuestion) next.value = L"等待回复";
    else if (waiting) next.value = L"等待审批";
    else if (s.status == ai_session::SessionStatus::Compacting) next.value = L"上下文压缩中";
    else if (s.status == ai_session::SessionStatus::Stale) next.value = L"运行超时";
    else if (s.status == ai_session::SessionStatus::ToolUse) next.value = L"执行工具";
    else if (s.status == ai_session::SessionStatus::Thinking) next.value = L"思考中";
    else next.value = L"运行中";

    auto clipDisplay = [](const Text& rawText, size_t maxChars) -> Text {
        auto isDisplaySpace = [](wchar_t ch) -> bool {
            return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == 0x00A0 || ch == 0x3000;
        };
        size_t b = 0;
        while (b < rawText.size() && isDisplaySpace(rawText[b])) ++b;
        size_t e = rawText.size();
        while (e > b && isDisplaySpace(rawText[e - 1])) --e;
        Text text = rawText.substr(b, e - b);
        if (text.size() <= maxChars) return text;
        if (maxChars <= 1) return text.substr(0, maxChars);
        return text.substr(0, maxChars - 1) + L"…";
    };

    if (isQuestion && !s.questionText.empty()) {
        next.detail = clipDisplay(Text(winrt::to_hstring(s.questionText)), 96);
    } else if (!s.approvalPrompt.empty() && waiting) {
        next.detail = clipDisplay(Text(winrt::to_hstring(s.approvalPrompt)), 96);
    } else if (s.status == ai_session::SessionStatus::Compacting) {
        next.detail = L"正在整理并压缩对话上下文";
    } else if (s.status == ai_session::SessionStatus::Stale) {
        next.detail = L"已超过 10 分钟无新事件，请检查终端是否卡住或异常退出";
    } else if (!s.currentTool.empty()) {
        next.detail = clipDisplay(Text(winrt::to_hstring(s.currentTool)), 96);
    } else if (s.status == ai_session::SessionStatus::Thinking) {
        next.detail = L"正在思考与规划";
    } else {
        next.detail = L"AI 编码会话运行中";
    }

    next.displayIndeterminate =
        (s.status == ai_session::SessionStatus::Thinking ||
         s.status == ai_session::SessionStatus::ToolUse ||
         s.status == ai_session::SessionStatus::Compacting);

    const bool multiQuestionOrMultiSelect =
        (s.questions.size() > 1) || (s.questions.size() == 1 && s.questions[0].multiSelect);

    next.blocks.clear();
    if (isQuestion) {
        Text qLabel = s.questionHeader.empty() ? L"提问" : clipDisplay(Text(winrt::to_hstring(s.questionHeader)), 24);
        Text qBody = clipDisplay(Text(winrt::to_hstring(s.questionText.empty() ? s.approvalPrompt : s.questionText)), 140);
        next.blocks.push_back({L"text", qBody, qLabel, 0.f});
        if (multiQuestionOrMultiSelect) {
            next.blocks.push_back({L"text", L"包含多题或多选，请交还终端完整作答", L"提示", 0.f});
        } else {
            const size_t previewCount = std::min<size_t>(s.options.size(), 6);
            for (size_t i = 0; i < previewCount; ++i) {
                Text optLine = clipDisplay(Text(winrt::to_hstring(s.options[i].label)), 32);
                if (!s.options[i].description.empty()) {
                    optLine += L" · " + clipDisplay(Text(winrt::to_hstring(s.options[i].description)), 48);
                }
                next.blocks.push_back({L"text", optLine, std::to_wstring(i + 1) + L".", 0.f});
            }
        }
    } else {
        if (!s.currentTool.empty()) {
            next.blocks.push_back({L"text", clipDisplay(Text(winrt::to_hstring(s.currentTool)), 120), L"当前动作", 0.f});
        }
        if (waiting && !s.approvalPrompt.empty()) {
            next.blocks.push_back({L"text", clipDisplay(Text(winrt::to_hstring(s.approvalPrompt)), 120), L"待确认", 0.f});
        }
    }

    next.buttons.clear();
    const auto buttonSpecs = ai_session::routing::buildAiSessionCardButtons(s, cfg.allowApproval, cfg.jumpToWindow);
    next.buttons.reserve(buttonSpecs.size());
    for (const auto& spec : buttonSpecs) {
        next.buttons.push_back({Text(winrt::to_hstring(spec.id)), Text(winrt::to_hstring(spec.label)), spec.enabled});
    }
    if (!s.lastFeedback.empty()) {
        next.extensionFeedback = Text(winrt::to_hstring(s.lastFeedback));
    }
    return true;
}

static hotkey_engine::HotkeyConfigMap hotkeyConfigFromSettings(const Object& config) {
    auto cfg = hotkey_engine::HotkeyConfigMap::defaults();
    if (auto raw = config.TryLookup(L"IslandHotkeys"); raw && raw.ValueType() == JsonValueType::Object) {
        auto obj = raw.GetObject();
        for (const auto& meta : hotkey_engine::kActionTable) {
            const auto keyW = winrt::to_hstring(meta.id);
            if (auto v = obj.TryLookup(keyW); v && v.ValueType() == JsonValueType::String) {
                cfg.set(meta.action, winrt::to_string(v.GetString()));
            }
        }
    }
    auto validation = hotkey_engine::validateBindings(cfg);
    return validation.ok ? validation.canonicalConfig : hotkey_engine::HotkeyConfigMap::defaults();
}

static Object hotkeyConfigToJson(const hotkey_engine::HotkeyConfigMap& cfg) {
    Object o;
    for (const auto& meta : hotkey_engine::kActionTable) {
        o.SetNamedValue(winrt::to_hstring(meta.id), str(winrt::to_hstring(cfg.get(meta.action))));
    }
    return o;
}

static bool parseIslandHotkeysObject(const Object& obj,
                                     hotkey_engine::HotkeyConfigMap baseCfg,
                                     hotkey_engine::HotkeyConfigMap& out,
                                     Text& errZh) {
    for (auto pair : obj) {
        const std::string actKey = winrt::to_string(pair.Key());
        auto act = hotkey_engine::parseActionId(actKey);
        if (!act) {
            errZh = L"未知的热键动作 ID";
            return false;
        }
        if (!pair.Value() || pair.Value().ValueType() != JsonValueType::String) {
            errZh = L"热键值必须为字符串";
            return false;
        }
        baseCfg.set(*act, winrt::to_string(pair.Value().GetString()));
    }
    out = std::move(baseCfg);
    return true;
}

static void recordHotkeyApplyReport(Settings& server,
                                    const hotkey_engine::HotkeyRegistrationReport& report) {
    std::scoped_lock lock(server.hotkeyLock);
    server.hotkeyReport = report;
    if (report.revision != 0) {
        server.hotkeyReportRevision.store(report.revision, std::memory_order_release);
    } else {
        server.hotkeyReportRevision.fetch_add(1, std::memory_order_acq_rel);
    }
}

static Object hotkeyReportToJson(const hotkey_engine::HotkeyConfigMap& cfg,
                                 const hotkey_engine::HotkeyRegistrationReport& rep) {
    Object root;
    root.SetNamedValue(L"bindings", hotkeyConfigToJson(cfg));
    root.SetNamedValue(L"revision", num(static_cast<double>(rep.revision)));
    root.SetNamedValue(L"allSucceeded", flag(rep.allSucceeded));
    root.SetNamedValue(L"registeredCount", num(static_cast<double>(rep.registeredCount)));
    root.SetNamedValue(L"disabledCount", num(static_cast<double>(rep.disabledCount)));
    root.SetNamedValue(L"failedCount", num(static_cast<double>(rep.failedCount)));
    if (!rep.errorCode.empty()) root.SetNamedValue(L"errorCode", str(winrt::to_hstring(rep.errorCode)));
    if (!rep.conflictHotkeyId.empty()) root.SetNamedValue(L"conflictHotkeyId", str(winrt::to_hstring(rep.conflictHotkeyId)));
    if (!rep.suggestedHotkey.empty()) root.SetNamedValue(L"suggestedHotkey", str(winrt::to_hstring(rep.suggestedHotkey)));
    if (!rep.messageZh.empty()) root.SetNamedValue(L"message", str(winrt::to_hstring(rep.messageZh)));
    Array entries;
    for (const auto& e : rep.entries) {
        Object eo;
        eo.SetNamedValue(L"actionId", str(winrt::to_hstring(e.actionId)));
        eo.SetNamedValue(L"win32Id", num(static_cast<double>(e.win32Id)));
        eo.SetNamedValue(L"hotkey", str(winrt::to_hstring(e.canonicalHotkey)));
        eo.SetNamedValue(L"status", str(winrt::to_hstring(hotkey_engine::registrationStatusString(e.status))));
        eo.SetNamedValue(L"systemError", num(static_cast<double>(e.systemError)));
        eo.SetNamedValue(L"conflictHotkeyId", str(winrt::to_hstring(e.conflictHotkeyId)));
        if (!e.suggestedHotkey.empty()) eo.SetNamedValue(L"suggestedHotkey", str(winrt::to_hstring(e.suggestedHotkey)));
        eo.SetNamedValue(L"message", str(winrt::to_hstring(e.messageZh)));
        entries.Append(eo);
    }
    root.SetNamedValue(L"entries", entries);
    return root;
}

static hotkey_engine::HotkeyRegistrationReport applyHotkeysOnHost(
    Settings& server, HWND window, const hotkey_engine::HotkeyConfigMap& cfg,
    const std::string& quickHotkey, bool rollbackOnFailure) {
    auto req = std::make_shared<Settings::HotkeyApplyRequest>();
    req->config = cfg;
    req->externalQuickHotkey = quickHotkey;
    req->rollbackOnFailure = rollbackOnFailure;
    req->generation = server.hotkeyApplyGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
    auto fut = req->result.get_future();
    server.pendingHotkeyApply.store(req);
    PostMessageW(window, Settings::hotkeysChanged, 0, 0);
    if (server.wake.value) SetEvent(server.wake.value);
    if (fut.wait_for(std::chrono::milliseconds(1500)) == std::future_status::ready) {
        return fut.get();
    }
    {
        std::scoped_lock applyLock(req->applyMutex);
        if (!req->finished.load(std::memory_order_acquire)) {
            req->cancelled.store(true, std::memory_order_release);
            auto pending = server.pendingHotkeyApply.load();
            if (pending == req) {
                server.pendingHotkeyApply.compare_exchange_strong(pending, std::shared_ptr<Settings::HotkeyApplyRequest>{});
            }
        }
    }
    if (fut.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        return fut.get();
    }
    if (req->finished.load(std::memory_order_acquire) &&
        fut.wait_for(std::chrono::milliseconds(50)) == std::future_status::ready) {
        return fut.get();
    }
    hotkey_engine::HotkeyRegistrationReport timeoutRep{};
    timeoutRep.allSucceeded = false;
    timeoutRep.errorCode = "HOTKEY_APPLY_TIMEOUT";
    timeoutRep.messageZh = "等待主窗口应用热键超时";
    return timeoutRep;
}

static Object usbDriveToJson(const usb_system::RemovableDriveInfo& d) {
    Object o;
    std::string letterStr = d.driveLetter ? std::string(1, d.driveLetter) : std::string{};
    o.SetNamedValue(L"driveLetter", str(winrt::to_hstring(letterStr)));
    o.SetNamedValue(L"rootPath", str(winrt::to_hstring(d.rootPath)));
    o.SetNamedValue(L"volumeLabel", str(winrt::to_hstring(d.volumeLabel)));
    o.SetNamedValue(L"deviceInstanceId", str(winrt::to_hstring(d.deviceInstanceId)));
    o.SetNamedValue(L"busType", str(winrt::to_hstring(d.busType)));
    o.SetNamedValue(L"totalBytes", num(static_cast<double>(d.totalBytes)));
    o.SetNamedValue(L"freeBytes", num(static_cast<double>(d.freeBytes)));
    o.SetNamedValue(L"isRemovable", flag(d.isRemovable));
    o.SetNamedValue(L"isSystemDrive", flag(d.isSystemDrive));
    o.SetNamedValue(L"ejectable", flag(d.ejectable));
    return o;
}

static void writeUsbActionResultToJson(const usb_system::UsbActionResult& r, const Object& out) {
    out.SetNamedValue(L"success", flag(r.ok));
    out.SetNamedValue(L"drive", str(winrt::to_hstring(r.driveRoot)));
    out.SetNamedValue(L"method", str(winrt::to_hstring(r.method)));
    if (!r.errorCode.empty()) out.SetNamedValue(L"errorCode", str(winrt::to_hstring(r.errorCode)));
    out.SetNamedValue(L"systemError", num(static_cast<double>(r.systemError)));
    if (r.vetoType != 0) out.SetNamedValue(L"vetoType", num(static_cast<double>(r.vetoType)));
    if (!r.vetoName.empty()) out.SetNamedValue(L"vetoName", str(winrt::to_hstring(r.vetoName)));
    out.SetNamedValue(L"message", str(winrt::to_hstring(r.messageZh)));
}

static Object toggleStatusToJson(const usb_system::SystemToggleStatus& st) {
    Object o;
    o.SetNamedValue(L"target", str(winrt::to_hstring(usb_system::toggleKindId(st.kind))));
    o.SetNamedValue(L"label", str(winrt::to_hstring(usb_system::toggleKindLabelZh(st.kind))));
    o.SetNamedValue(L"supported", flag(st.supported));
    o.SetNamedValue(L"available", flag(st.available));
    o.SetNamedValue(L"enabled", st.enabled.has_value() ? flag(*st.enabled) : nil());
    o.SetNamedValue(L"state", str(winrt::to_hstring(st.state)));
    if (!st.errorCode.empty()) o.SetNamedValue(L"errorCode", str(winrt::to_hstring(st.errorCode)));
    o.SetNamedValue(L"systemError", num(static_cast<double>(st.systemError)));
    if (!st.messageZh.empty()) o.SetNamedValue(L"message", str(winrt::to_hstring(st.messageZh)));
    return o;
}

static void writeToggleResultToJson(const usb_system::SystemToggleResult& r, const Object& out) {
    out.SetNamedValue(L"success", flag(r.ok));
    out.SetNamedValue(L"target", str(winrt::to_hstring(r.target)));
    out.SetNamedValue(L"previousEnabled", r.previousEnabled.has_value() ? flag(*r.previousEnabled) : nil());
    out.SetNamedValue(L"currentEnabled", r.currentEnabled.has_value() ? flag(*r.currentEnabled) : nil());
    out.SetNamedValue(L"state", str(winrt::to_hstring(r.state)));
    if (!r.errorCode.empty()) out.SetNamedValue(L"errorCode", str(winrt::to_hstring(r.errorCode)));
    out.SetNamedValue(L"systemError", num(static_cast<double>(r.systemError)));
    out.SetNamedValue(L"message", str(winrt::to_hstring(r.messageZh)));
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
                loadNormalizedSettingsFromFile(file, config);
            }
        } catch (...) {
            invalidSettings = true;
            config = defaults();
            recordRuntimeError(diagnostics::ErrorCategory::Config, "SETTINGS_LOAD_FAILED",
                               L"settings.json 读取失败，原文件已保留", L"startup");
        }
    }
    reconcileAutoStartFromSystem(true, true);
    imAggregator.configure(imConfigFromSettings(config));
    server.mediaPolicy.store(policyOf(config));
    {
        std::scoped_lock lock(server.hotkeyLock);
        server.desiredHotkeys = hotkeyConfigFromSettings(config);
        server.desiredQuickHotkey = winrt::to_string(field(config, L"QuickReminderHotkey"));
    }
    if (server.media && !testPipe()) {
        try { binding.change(Shortcut::parse(field(config,L"QuickReminderHotkey"))); }
        catch (const wchar_t* message) {
            recordRuntimeError(diagnostics::ErrorCategory::Hotkey, "HOTKEY_REGISTER_FAILED",
                               message ? View(message) : View(L"全局快捷键注册失败"), L"startup");
        }
    }
    extensions.load(directory);
    configurePluginCards();
    pluginCards.refresh(GetTickCount64(), true);
    focus.load(directory);
    running = focus.hasRunning();
    if (!focus.pendingRecoveryTransitions.empty()) {
        pendingTimerTransitions.enqueueBatch(focus.pendingRecoveryTransitions);
        focus.pendingRecoveryTransitions.clear();
    }
    tasks.load(directory);
    stats.load(directory,tasks.today);
    automation.load(directory,tasks.today);
    if (!stats.error.empty()) {
        recordRuntimeError(diagnostics::ErrorCategory::Storage, "STATS_LOAD_FAILED", stats.error, L"startup");
    }
    notifications.load(directory,static_cast<unsigned>(std::clamp(config.GetNamedNumber(L"NotificationHistoryDays"),1.,30.)));
    calendarReminderEngine.load(directory, unixNowModel());
    {
        auto safeN = [&](std::wstring_view k, double def) {
            auto v = config.TryLookup(k);
            return (v && v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber())) ? v.GetNumber() : def;
        };
        auto safeB = [&](std::wstring_view k, bool def) {
            auto v = config.TryLookup(k);
            return (v && v.ValueType() == JsonValueType::Boolean) ? v.GetBoolean() : def;
        };
        auto readIgnoredProcesses = [&](const Object& cfgObj) {
            std::vector<Text> procs;
            if (auto pv = cfgObj.TryLookup(L"ClipboardIgnoredProcesses"); pv && pv.ValueType() == JsonValueType::Array) {
                for (const auto& item : pv.GetArray()) {
                    if (item.ValueType() == JsonValueType::String) {
                        procs.push_back(Text(item.GetString()));
                    }
                }
            }
            return procs;
        };
        fileShelf.load(directory,
            FileShelf::clampMaxItems(safeN(L"FileShelfMaxItems", 24.)),
            FileShelf::clampTtlHours(safeN(L"FileShelfTtlHours", 0.)),
            safeB(L"FileShelfAutoClearAfterDrag", false));
        clipboardHistory.load(directory,
            ClipboardHistory::clampMaxItems(safeN(L"ClipboardMaxItems", 50.)),
            ClipboardHistory::clampMaxItemBytes(safeN(L"ClipboardMaxItemBytes", 65536.)),
            safeB(L"ClipboardExcludeSensitive", true),
            readIgnoredProcesses(config));
        server.clipboardEnabled.store(safeB(L"ClipboardHistoryEnabled", false), std::memory_order_relaxed);
        server.fileShelfEnabled.store(safeB(L"FileShelfEnabled", true), std::memory_order_relaxed);
        notificationInbox.load(directory, NotificationInbox::clampMaxItems(safeN(L"NotificationInboxMaxItems", 80.)));
        notificationInbox.syncFromNotifications(notifications);
    }
    nextPrune = GetTickCount64()+3600000;
    refreshDisplays();
    updater.configure(directory, [settings = &server]() {
        settings->send(L"refresh");
        SetEvent(settings->wake.value);
    }, testPipe() ? environment(L"DOTISLE_TEST_UPDATE_ENDPOINT") : Text{});
    refreshWidgetSources();
    hydrationDate = field(config,L"WaterDate");
    {
        auto wv = config.TryLookup(L"WaterMl");
        const double rawWater = (wv && wv.ValueType() == JsonValueType::Number && std::isfinite(wv.GetNumber())) ? wv.GetNumber() : 0.0;
        hydrationDrankMl = static_cast<int>(std::lround(std::clamp(rawWater, 0.0, 50000.0)));
    }
    const auto aiCfg = aiSessionConfigFrom(config, !testPipe());
    aiSessions.setConfig(aiCfg);
    aiSessions.setSuspended(server.locked || server.fullscreenSuppressed || server.manual || !enabled);
    aiSessions.setSearchPaths(ai_session::defaultSearchPaths(directory));
    aiSessions.startBackground([this] {
        aiSessionsDirty.store(true, std::memory_order_relaxed);
        SetEvent(server.wake.value);
    });
    aiSessions.setQuotaIngestHandler([this](std::string_view payload, int64_t nowSec) -> size_t {
        const size_t ingested = quotaMonitor.ingestBridgePayload(payload, nowSec);
        if (ingested > 0) {
            SetEvent(server.wake.value);
        }
        return ingested;
    });
    if (aiCfg.enabled) {
        const Text hookPipe = testPipe()
            ? (L"\\\\.\\pipe\\" + server.name + L".AgentHook")
            : Text(L"\\\\.\\pipe\\DotIsle.AgentHook");
        aiSessions.startHookServer(hookPipe, [this] {
            aiSessionsDirty.store(true, std::memory_order_relaxed);
            SetEvent(server.wake.value);
        });
        if (const auto hookPort = resolveHttpHookPort(testPipe()); hookPort.has_value()) {
            aiSessions.startHttpHookServer(
                *hookPort,
                ai_session::http_security::loadOrCreatePersistedHookToken(directory));
        }
    }
    if (testPipe()) {
        auto delayEnv = environment(L"DOTISLE_TEST_TELEMETRY_DELAY_MS");
        if (!delayEnv.empty()) {
            try {
                unsigned long parsed = std::stoul(delayEnv);
                testTelemetryDelayMs = std::min<uint64_t>(parsed, 2000);
            } catch (...) {
                testTelemetryDelayMs = 0;
            }
        }
    }
    initializeModules();
    startAsyncWorkers();
    refreshEnvironmentCache(GetTickCount64());
    requestMetricsAsync(GetTickCount64(),desktopGpu,desktopNet,desktopDisk,false,false,true);
    publish();
    // 首次使用未完成新手实操教程时（仅以本应用 Data\settings.json 为准，数据丢失或重装后自动重弹），自动进入新手教程；损坏配置只读态（State C）下禁止自动弹出
    if (server.media && !testPipe() && !invalidSettings && !config.GetNamedBoolean(L"GesturePracticeSeen", false)) {
        try {
            Object target;
            target.SetNamedValue(L"page", str(L"gestureTutorial"));
            showCenter(target);
        } catch (...) {}
    } else if ((server.media && !testPipe()) || (testPipe() && !environment(L"DOTISLE_TEST_WIDGETS").empty())) {
        try { startCenter(true); } catch (...) {
            recordRuntimeError(diagnostics::ErrorCategory::Ipc, "CENTER_START_FAILED",
                               L"无法启动本地 API 和控制中心", L"startup");
        }
    }
}

Model::~Model() {
    clearWorkbench();
    stopAsyncWorkers();
    terminateOwnedProcesses();
}

void Model::terminateOwnedProcesses() {
    if (testPipe()) return;
    // 先等待受控控制中心进程通过管道/watchOwner 优雅退出
    if (child.value) {
        WaitForSingleObject(child.value, 300);
        if (WaitForSingleObject(child.value, 0) == WAIT_TIMEOUT) {
            TerminateProcess(child.value, 0);
            WaitForSingleObject(child.value, 300);
        }
        CloseHandle(child.value);
        child.value = nullptr;
    }
    // 原子终止受 Job 绑定的整棵子进程树（LyricIsland.Center.exe / --desktop-host / --lyrics-worker）
    if (childJob.value) {
        TerminateJobObject(childJob.value, 0);
        CloseHandle(childJob.value);
        childJob.value = nullptr;
    }
    // 兜底清理同安装目录独立拉起的 LyricIsland.Center.exe（如用户先启动控制中心再拉起主进程）
    if (center.empty()) return;
    std::error_code ec;
    const std::wstring targetPath = std::filesystem::weakly_canonical(center, ec).wstring();
    const std::wstring expectedPath = targetPath.empty() ? center.wstring() : targetPath;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    std::vector<DWORD> pids;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"LyricIsland.Center.exe") == 0) {
                pids.push_back(pe.th32ProcessID);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    for (DWORD pid : pids) {
        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
        if (!hProc) continue;
        wchar_t imgBuf[32768]{};
        DWORD imgLen = ARRAYSIZE(imgBuf);
        if (QueryFullProcessImageNameW(hProc, 0, imgBuf, &imgLen) && imgLen > 0) {
            const std::wstring procPath = std::filesystem::weakly_canonical(std::filesystem::path(imgBuf), ec).wstring();
            const std::wstring cmpPath = procPath.empty() ? std::wstring(imgBuf) : procPath;
            if (_wcsicmp(cmpPath.c_str(), expectedPath.c_str()) == 0) {
                if (WaitForSingleObject(hProc, 250) == WAIT_TIMEOUT) {
                    TerminateProcess(hProc, 0);
                    WaitForSingleObject(hProc, 300);
                }
            }
        }
        CloseHandle(hProc);
    }
}

void Model::startAsyncWorkers() {
    auto delayMs = testTelemetryDelayMs;
    const auto waitTestDelay = [delayMs](const std::atomic<bool>& cancelled) {
        const auto deadline = std::chrono::steady_clock::now()+std::chrono::milliseconds(static_cast<int64_t>(delayMs));
        while (std::chrono::steady_clock::now()<deadline) {
            if (cancelled.load(std::memory_order_acquire)) return false;
            Sleep(5);
        }
        return !cancelled.load(std::memory_order_acquire);
    };
    auto sampler = std::make_shared<SystemMetrics>();
    auto metricsComInit = std::make_shared<bool>(false);
    metricsWorker.start(
        [sampler, waitTestDelay](const async_telemetry::MetricsSampleRequest& req,
                           const std::atomic<bool>& cancelled,
                           async_telemetry::SystemMetricsSnapshot& out) -> bool {
            if (!waitTestDelay(cancelled)) return false;
            if (cancelled.load(std::memory_order_acquire)) return false;
            sampler->sample(req.nowMs, req.collectGpu, req.collectNet, req.collectDisk, req.collectMic);
            if (cancelled.load(std::memory_order_acquire)) return false;
            out = sampler->exportSnapshot(req.nowMs);
            if (req.collectVolume) {
                Volume v;
                v.apply();
                out.volumeSampled = (v.level >= 0);
                out.volumeLevel = v.level;
                out.volumeMuted = v.muted;
            }
            return !cancelled.load(std::memory_order_acquire);
        },
        async_telemetry::coalesceMetricsRequest,
        [metricsComInit]() {
            HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            *metricsComInit = SUCCEEDED(hr);
        },
        [sampler, metricsComInit]() {
            // 在工作线程退出且 COM 反初始化之前释放 PDH 句柄
            if (sampler->pdhQuery) {
                sampler->~SystemMetrics();
                new (sampler.get()) SystemMetrics();
            }
            if (*metricsComInit) {
                CoUninitialize();
                *metricsComInit = false;
            }
        });

    batteryWorker.start(
        [waitTestDelay](const async_telemetry::BatterySampleRequest&,
                  const std::atomic<bool>& cancelled,
                  std::vector<WirelessBattery>& out) -> bool {
            if (!waitTestDelay(cancelled)) return false;
            if (cancelled.load(std::memory_order_acquire)) return false;
            out = queryWirelessBatteries();
            return !cancelled.load(std::memory_order_acquire);
        });

    auto coverComInit = std::make_shared<bool>(false);
    coverWorker.start(
        [](const CoverWriteRequest& req,
           const std::atomic<bool>& cancelled,
           CoverWriteResult& out) -> bool {
            std::error_code ec;
            if (!req.oldPath.empty()) {
                std::filesystem::remove(req.oldPath, ec);
            }
            if (!req.art || cancelled.load(std::memory_order_acquire)) {
                out.art = nullptr;
                out.coverPath.clear();
                return true;
            }
            std::filesystem::create_directories(req.cacheDir, ec);
            auto nextPath = req.cacheDir / (L"cover-preview-" + std::to_wstring(req.seq) + L".png");
            if (cancelled.load(std::memory_order_acquire)) return false;
            if (!saveCoverPreviewPng(*req.art, nextPath)) {
                return false;
            }
            out.art = req.art;
            out.coverPath = std::move(nextPath);
            return true;
        },
        {},
        [coverComInit]() {
            HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            *coverComInit = SUCCEEDED(hr);
        },
        [coverComInit]() {
            if (*coverComInit) {
                CoUninitialize();
                *coverComInit = false;
            }
        });
}

void Model::stopAsyncWorkers() {
    setWorkbenchVisible(false);
    coverWorker.stop();
    batteryWorker.stop();
    metricsWorker.stop();
}

bool Model::requestMetricsAsync(ULONGLONG now, bool collectGpu, bool collectNet, bool collectDisk,
                                bool collectMic, bool collectVolume, bool force) {
    if (!force && now < nextMetricsRequest && !collectVolume) return false;
    nextMetricsRequest = now + 1000;
    async_telemetry::MetricsSampleRequest req{};
    req.nowMs = now;
    req.collectGpu = collectGpu;
    req.collectNet = collectNet;
    req.collectDisk = collectDisk;
    req.collectMic = collectMic;
    req.collectVolume = collectVolume;
    return metricsWorker.request(req);
}

bool Model::requestBatteriesAsync(ULONGLONG now) {
    return batteryWorker.request(async_telemetry::BatterySampleRequest{now});
}

void Model::refreshEnvironmentCache(ULONGLONG now) {
    if (!centerFrontendCache.isFresh(now)) {
        const bool exists = std::filesystem::is_regular_file(center);
        if (centerFrontendCache.update(exists, now)) {
            cacheTracker.markDirty(ipc_cache::SnapshotDomain::Environment);
        }
    }
    if (!desktopDllCache.isFresh(now)) {
        std::error_code ec;
        const bool exists = std::filesystem::is_regular_file(currentModuleAppDir() / L"dotisle_desktop.dll", ec);
        if (desktopDllCache.update(exists, now)) {
            cacheTracker.markDirty(ipc_cache::SnapshotDomain::Environment);
        }
    }
    auto theme = field(config, L"SettingsTheme");
    if (theme == L"System" && !systemDarkCache.isFresh(now)) {
        DWORD light = 1, size = sizeof(light);
        RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
        if (systemDarkCache.update(light == 0, now)) {
            cacheTracker.markDirty(ipc_cache::SnapshotDomain::Environment);
        }
    }
    if (!calendarSourcesCache.isFresh(now)) {
        auto parsed = calendarSourcesFromJson(config, testPipe() ? Path{} : directory, true);
        if (calendarSourcesCache.update(std::move(parsed), now)) {
            cacheTracker.markDirty(ipc_cache::SnapshotDomain::Calendar);
        }
    }
}

bool Model::drainAsyncResults() {
    bool changed = false;
    if (auto latest = workbenchWorker.takeLatest(); latest && workbenchVisible && workbenchEnabled()) {
        workbenchReadings = std::move(latest->value);
        if (!workbenchReadings.error.empty()) {
            auto reply = std::make_shared<Settings::QuickReply>();
            reply->message = workbenchReadings.error;
            server.workbenchActionReply.store(reply);
            PostMessageW(window,Settings::workbenchReady,1,0);
        }
        changed = true;
    }
    if (auto latest = metricsWorker.takeLatest()) {
        const auto& next = latest->value;
        const bool visualDelta =
            next.cpuPercent != metrics.cpuPercent ||
            next.memPercent != metrics.memPercent ||
            next.gpuPercent != metrics.gpuPercent ||
            next.diskPercent != metrics.diskPercent ||
            next.hostBatteryPercent != metrics.hostBatteryPercent ||
            next.hostBatteryCharging != metrics.hostBatteryCharging ||
            next.micMuted != metrics.micMuted ||
            next.micInUse != metrics.micInUse ||
            std::abs(next.netRxKbps - metrics.netRxKbps) > 0.2 ||
            std::abs(next.netTxKbps - metrics.netTxKbps) > 0.2 ||
            std::abs(next.diskReadKbps - metrics.diskReadKbps) > 0.2 ||
            std::abs(next.diskWriteKbps - metrics.diskWriteKbps) > 0.2;
        metrics = next;
        if (workbenchVisible && next.cpuPercent>=0) {
            workbenchCpuHistory.push_back(next.cpuPercent);
            if (workbenchCpuHistory.size()>20) workbenchCpuHistory.erase(workbenchCpuHistory.begin());
            changed=true;
        }
        if (workbenchVisible && next.memPercent>=0) {
            workbenchMemHistory.push_back(next.memPercent);
            if (workbenchMemHistory.size()>20) workbenchMemHistory.erase(workbenchMemHistory.begin());
            changed=true;
        }
        if (next.volumeSampled) {
            desktopVolume.level = next.volumeLevel;
            desktopVolume.muted = next.volumeMuted;
        }
        cacheTracker.markDirty(ipc_cache::SnapshotDomain::Telemetry);
        if (visualDelta) changed = true;
    }
    if (auto bat = batteryWorker.takeLatest()) {
        batteries = std::move(bat->value);
        cachedBatteries = nullptr;
        cacheTracker.markDirty(ipc_cache::SnapshotDomain::Telemetry);
        changed = true;
    }
    if (changed && allowAlerts() && !testPipe()) {
        std::vector<battery_alert::BatteryReading> readings;
        if (metrics.hostBatteryPercent >= 0) {
            readings.push_back(battery_alert::BatteryReading{
                .deviceId = "host:battery",
                .name = "本机电池",
                .percent = metrics.hostBatteryPercent,
                .isHost = true,
                .charging = metrics.hostBatteryCharging,
            });
        }
        for (const auto& b : batteries) {
            if (b.percent < 0) continue;
            const std::string nameUtf8 = wideToUtf8Model(b.name);
            readings.push_back(battery_alert::BatteryReading{
                .deviceId = "bt:" + nameUtf8,
                .name = nameUtf8,
                .percent = b.percent,
                .isHost = false,
                .charging = false,
            });
        }
        if (!readings.empty()) {
            const auto alerts = lowBatteryAlerts.evaluate(readings, GetTickCount64());
            for (const auto& a : alerts) {
                Activity card;
                card.card = Card::notice;
                card.id = L"battery:low";
                card.title = a.isHost ? L"电量不足" : L"外设电量不足";
                card.detail = utf8ToWideModel(a.name);
                card.value = std::to_wstring(a.percent) + L"%";
                card.running = true;
                track(L"batteryLow", card, true);
            }
        }
    }
    if (auto cov = coverWorker.takeLatest()) {
        if (cov->value.art == requestedCoverArt) {
            lastCoverArt = cov->value.art;
            lastCoverPath = std::move(cov->value.coverPath);
            cacheTracker.markDirty(ipc_cache::SnapshotDomain::Media);
            changed = true;
        }
    }
    refreshEnvironmentCache(GetTickCount64());
    return changed;
}

uint64_t Model::stateRevision() const noexcept {
    return cacheTracker.modelRevision();
}

Object Model::perfDiagnostics() const {
    const auto diag = cacheTracker.diagnostics();
    Object out;
    out.SetNamedValue(L"modelRevision", num(static_cast<double>(diag.modelRevision)));
    out.SetNamedValue(L"snapshotFullHits", num(static_cast<double>(diag.fullHits)));
    out.SetNamedValue(L"snapshotFullMisses", num(static_cast<double>(diag.fullMisses)));
    out.SetNamedValue(L"todosRebuilds", num(static_cast<double>(tasks.listRebuildCount)));
    out.SetNamedValue(L"rulesRebuilds", num(static_cast<double>(automation.listRebuildCount)));
    out.SetNamedValue(L"timersRebuilds", num(static_cast<double>(focus.listRebuildCount)));
    out.SetNamedValue(L"notificationsRebuilds", num(static_cast<double>(notifications.listRebuildCount)));
    out.SetNamedValue(L"centerFrontendProbes", num(static_cast<double>(centerFrontendCache.probeCount())));
    out.SetNamedValue(L"desktopDllProbes", num(static_cast<double>(desktopDllCache.probeCount())));
    out.SetNamedValue(L"focusTimersCacheHits", num(static_cast<double>(focusTimersCacheGuard.hits())));
    out.SetNamedValue(L"focusTimersCacheRebuilds", num(static_cast<double>(focusTimersCacheGuard.rebuilds())));
    out.SetNamedValue(L"systemDarkProbes", num(static_cast<double>(systemDarkCache.probeCount())));
    out.SetNamedValue(L"calendarSourcesProbes", num(static_cast<double>(calendarSourcesCache.probeCount())));
    out.SetNamedValue(L"telemetryAsyncDispatches", num(static_cast<double>(metricsWorker.submittedCount())));
    out.SetNamedValue(L"telemetryCompletedSamples", num(static_cast<double>(metricsWorker.completedCount())));
    out.SetNamedValue(L"batteryAsyncDispatches", num(static_cast<double>(batteryWorker.submittedCount())));
    out.SetNamedValue(L"batteryCompletedSamples", num(static_cast<double>(batteryWorker.completedCount())));
    out.SetNamedValue(L"coverAsyncWrites", num(static_cast<double>(coverWorker.submittedCount())));
    out.SetNamedValue(L"coverCompletedWrites", num(static_cast<double>(coverWorker.completedCount())));
    out.SetNamedValue(L"workbenchVisible",flag(workbenchVisible));
    out.SetNamedValue(L"workbenchSamplerRunning",flag(workbenchWorker.isRunning()));
    out.SetNamedValue(L"workbenchSamplesRequested",num(static_cast<double>(workbenchWorker.submittedCount())));
    out.SetNamedValue(L"workbenchSamplesCompleted",num(static_cast<double>(workbenchWorker.completedCount())));
    return out;
}

void Model::advancePractice(View step) {
    if (!practice.active || practice.index >= practice.steps.size()) return;
    if (practice.steps[practice.index] != step) return;
    ++practice.index;
    practice.until = GetTickCount64() + 180000;
    publish(false);
    SetEvent(server.wake.value);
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
    SetEvent(server.wake.value);
}

void Model::markStateChanged() {
    // 使用独立 stateGeneration，绝不污染锁屏专注状态机的 generation 代次
    stateGeneration += 1.0;
    server.generation.fetch_add(1, std::memory_order_relaxed);
    centerSettings = nullptr;
    cachedPluginCards = nullptr;
    cachedOverviewWidgets = nullptr;
    cachedPersistent = nullptr;
    cachedPersistentActivity.reset();
    cachedFocusTimers = nullptr;
    focusTimersCacheGuard.invalidate();
    desktopDllCache.invalidate();
    systemDarkCache.invalidate();
    calendarSourcesCache.invalidate();
    cacheTracker.markAllDirty();
    if (server.wake.value) SetEvent(server.wake.value);
}

void Model::recordRuntimeError(diagnostics::ErrorCategory category, std::string_view code, View message, View context) {
    error = Text(message);
    const std::string msgUtf8 = wideToUtf8Model(message);
    const std::string ctxUtf8 = wideToUtf8Model(context);
    errorRing.push(category, code, msgUtf8, ctxUtf8, unixNowModel() * 1000LL);
    if (!directory.empty()) {
        static crash_diag::RollingFileLogger s_runtimeLogger;
        static std::once_flag s_loggerInit;
        std::call_once(s_loggerInit, [&] {
            s_runtimeLogger.configure(directory / L"Logs" / L"runtime.log");
        });
        std::string line = std::string(code) + ": " + msgUtf8;
        if (!ctxUtf8.empty()) {
            line += " [ctx=" + ctxUtf8 + "]";
        }
        s_runtimeLogger.append("ERROR", diagnostics::categoryToString(category), line);
    }
}

// 成功返回空指针。错误消息由静态字符串提供，保证 IPC 捕获异常时仍然有效。
const wchar_t* Model::openValidatedMeetingUrl(const std::string& urlUtf8, View sourceTag) {
    if (urlUtf8.empty() || !calendar::validateCalendarUrl(urlUtf8)) {
        recordRuntimeError(diagnostics::ErrorCategory::Ipc, "LAUNCH_TARGET_BLOCKED",
                           L"会议链接无效或不安全（仅允许公网 https:// 地址）", sourceTag);
        return L"会议链接无效或不安全（仅允许公网 https:// 地址）";
    }
    launch_security::LaunchTargetPolicy meetingPolicy{};
    meetingPolicy.allowHttps = true;
    meetingPolicy.allowMailto = false;
    meetingPolicy.allowLocalPath = false;
    const auto meetingCheck = launch_security::ValidateLaunchTarget(std::string_view(urlUtf8), meetingPolicy);
    if (!meetingCheck.ok) {
        recordRuntimeError(diagnostics::ErrorCategory::Ipc, "LAUNCH_TARGET_BLOCKED",
                           meetingCheck.errorWide, sourceTag);
        return L"会议链接未通过安全策略校验";
    }
    const auto urlW = utf8ToWideModel(urlUtf8);
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", urlW.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
        return L"无法打开会议链接";
    }
    return nullptr;
}

Array Model::recentErrorsJson() const {
    Array arr;
    const auto snap = errorRing.snapshot();
    for (const auto& rec : snap.entries) {
        Object item;
        item.SetNamedValue(L"seq", num(static_cast<double>(rec.seq)));
        item.SetNamedValue(L"timestampMs", num(static_cast<double>(rec.timestampMs)));
        item.SetNamedValue(L"category", str(utf8ToWideModel(diagnostics::categoryToString(rec.category))));
        item.SetNamedValue(L"code", str(utf8ToWideModel(rec.code)));
        item.SetNamedValue(L"message", str(utf8ToWideModel(rec.message)));
        item.SetNamedValue(L"context", str(utf8ToWideModel(rec.context)));
        arr.Append(item);
    }
    return arr;
}

Object Model::errorSummaryJson() const {
    const auto snap = errorRing.snapshot();
    Object summary;
    summary.SetNamedValue(L"capacity", num(static_cast<double>(snap.capacity)));
    summary.SetNamedValue(L"totalRecorded", num(static_cast<double>(snap.totalRecorded)));
    summary.SetNamedValue(L"retainedCount", num(static_cast<double>(snap.entries.size())));
    summary.SetNamedValue(L"droppedCount", num(static_cast<double>(snap.droppedCount)));
    return summary;
}

bool Model::saveSettings(const Object& next) const {
    if (!settings_merge::canPersistSettings(invalidSettings, !directory.empty())) return false;
    saveJson(directory/L"settings.json", next);
    return true;
}

bool Model::reloadSettings(Text* outError, bool reloadData) {
    Object next = defaults();
    auto safeNum = [](const Object& obj, std::wstring_view key, double fallback) {
        auto v = obj.TryLookup(key);
        if (v && v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber())) {
            return v.GetNumber();
        }
        return fallback;
    };
    if (!directory.empty()) {
        try {
            auto file = directory / L"settings.json";
            std::error_code ec;
            if (std::filesystem::exists(file, ec) && !ec) {
                loadNormalizedSettingsFromFile(file, next);
            }
        } catch (...) {
            invalidSettings = true;
            recordRuntimeError(diagnostics::ErrorCategory::Config, "SETTINGS_LOAD_FAILED",
                               L"settings.json 读取失败，原文件已保留", L"reloadSettings");
            if (outError) *outError = error;
            return false;
        }
    }
    invalidSettings = false;
    error.clear();
    config = next;
    reconcileAutoStartFromSystem(true, true);
    server.mediaPolicy.store(policyOf(config));
    hydrationDate = field(config, L"WaterDate");
    hydrationDrankMl = static_cast<int>(std::lround(std::clamp(safeNum(config, L"WaterMl", 0.0), 0.0, 50000.0)));
    // 6.0.2 全量子系统热重载（配置导入/外部写入后完整刷新全部持久化子系统，避免旧内存态脏回写覆盖磁盘）
    if (reloadData && !directory.empty()) {
        dirtyTimers = false;
        extensions.load(directory);
        focus.load(directory);
        running = focus.hasRunning();
        pendingTimerTransitions.clear();
        if (!focus.pendingRecoveryTransitions.empty()) {
            pendingTimerTransitions.enqueueBatch(focus.pendingRecoveryTransitions);
            focus.pendingRecoveryTransitions.clear();
        }
        tasks.load(directory);
        stats.load(directory, tasks.today);
        automation.load(directory, tasks.today);
        calendarReminderEngine.load(directory, unixNowModel());
        pendingCalendarReminders.clear();
        calendarSourcesCache.invalidate();
        cachedFocusTimers = nullptr;
        cachedPluginCards = nullptr;
        cacheTracker.markDirty(ipc_cache::SnapshotDomain::Timers);
        cacheTracker.markDirty(ipc_cache::SnapshotDomain::Todos);
        cacheTracker.markDirty(ipc_cache::SnapshotDomain::Rules);
        cacheTracker.markDirty(ipc_cache::SnapshotDomain::PluginCards);
    }
    imAggregator.configure(imConfigFromSettings(config));
    configurePluginCards();
    pluginCards.refresh(GetTickCount64(), true);
    const auto prevAiCfg = aiSessions.config();
    const auto nextAiCfg = aiSessionConfigFrom(config, !testPipe());
    aiSessions.setConfig(nextAiCfg);
    if (nextAiCfg.enabled && !prevAiCfg.enabled) {
        const Text hookPipe = testPipe()
            ? (L"\\\\.\\pipe\\" + server.name + L".AgentHook")
            : Text(L"\\\\.\\pipe\\DotIsle.AgentHook");
        aiSessions.startHookServer(hookPipe, [this] {
            aiSessionsDirty.store(true, std::memory_order_relaxed);
            SetEvent(server.wake.value);
        });
        if (const auto hookPort = resolveHttpHookPort(testPipe()); hookPort.has_value()) {
            aiSessions.startHttpHookServer(
                *hookPort,
                ai_session::http_security::loadOrCreatePersistedHookToken(directory));
        }
    } else if (!nextAiCfg.enabled) {
        aiSessions.stopHookServer();
    }
    {
        auto safeB = [&](std::wstring_view k, bool def) {
            auto v = config.TryLookup(k);
            return (v && v.ValueType() == JsonValueType::Boolean) ? v.GetBoolean() : def;
        };
        std::vector<Text> clipIgnored;
        if (auto pv = config.TryLookup(L"ClipboardIgnoredProcesses"); pv && pv.ValueType() == JsonValueType::Array) {
            for (const auto& item : pv.GetArray()) {
                if (item.ValueType() == JsonValueType::String) clipIgnored.push_back(Text(item.GetString()));
            }
        }
        const unsigned shelfMaxItems = FileShelf::clampMaxItems(safeNum(config, L"FileShelfMaxItems", 24.));
        const unsigned shelfTtlHours = FileShelf::clampTtlHours(safeNum(config, L"FileShelfTtlHours", 0.));
        const bool shelfAutoClear = safeB(L"FileShelfAutoClearAfterDrag", false);
        const unsigned clipMaxItems = ClipboardHistory::clampMaxItems(safeNum(config, L"ClipboardMaxItems", 50.));
        const unsigned clipMaxBytes = ClipboardHistory::clampMaxItemBytes(safeNum(config, L"ClipboardMaxItemBytes", 65536.));
        const bool clipExcludeSensitive = safeB(L"ClipboardExcludeSensitive", true);
        const unsigned historyDays = static_cast<unsigned>(std::lround(std::clamp(safeNum(config, L"NotificationHistoryDays", 7.), 1., 30.)));
        const unsigned inboxMaxItems = NotificationInbox::clampMaxItems(safeNum(config, L"NotificationInboxMaxItems", 80.));
        if (!directory.empty()) {
            clipboardHistory.load(directory, clipMaxItems, clipMaxBytes, clipExcludeSensitive, clipIgnored);
            updater.reloadPersistedState();
        } else {
            clipboardHistory.configure(clipMaxItems, clipMaxBytes, clipExcludeSensitive, clipIgnored);
        }
        if (reloadData && !directory.empty()) {
            fileShelf.load(directory, shelfMaxItems, shelfTtlHours, shelfAutoClear);
            notifications.load(directory, historyDays);
            notificationInbox.load(directory, inboxMaxItems);
        } else {
            fileShelf.configure(shelfMaxItems, shelfTtlHours, shelfAutoClear);
            notificationInbox.setMaxItems(inboxMaxItems);
            notifications.prune(historyDays);
        }
        server.clipboardEnabled.store(safeB(L"ClipboardHistoryEnabled", false), std::memory_order_relaxed);
        server.fileShelfEnabled.store(safeB(L"FileShelfEnabled", true), std::memory_order_relaxed);
        notificationInbox.syncFromNotifications(notifications);
    }
    if (server.media && !testPipe()) {
        try { binding.change(Shortcut::parse(field(config, L"QuickReminderHotkey"))); }
        catch (const wchar_t* message) {
            recordRuntimeError(diagnostics::ErrorCategory::Hotkey, "HOTKEY_REGISTER_FAILED",
                               message ? View(message) : View(L"全局快捷键注册失败"), L"reloadSettings");
        } catch (...) {
            recordRuntimeError(diagnostics::ErrorCategory::Hotkey, "HOTKEY_REGISTER_FAILED",
                               L"全局快捷键注册失败", L"reloadSettings");
        }
    }
    {
        const auto reloadedHotkeys = hotkeyConfigFromSettings(config);
        const auto reloadedQuick = winrt::to_string(field(config, L"QuickReminderHotkey"));
        {
            std::scoped_lock lock(server.hotkeyLock);
            server.desiredHotkeys = reloadedHotkeys;
            server.desiredQuickHotkey = reloadedQuick;
        }
        const auto report = applyHotkeysOnHost(server, window, reloadedHotkeys, reloadedQuick, false);
        if (!report.allSucceeded) {
            recordHotkeyApplyReport(server, report);
            if (!report.messageZh.empty()) {
                error = winrt::to_hstring(report.messageZh);
                if (outError) *outError = error;
            }
        }
    }
    refreshWidgetSources();
    markStateChanged();
    publish(false);
    return true;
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
        saveSettings(next);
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
        const std::string nextQuick = winrt::to_string(shortcut.label);
        const auto islandCfg = hotkeyConfigFromSettings(config);
        const auto conflict = hotkey_engine::validateBindings(islandCfg, nextQuick);
        if (!conflict.ok) {
            Text message = conflict.messageZh.empty()
                ? Text(L"快速提醒快捷键与全局热键冲突")
                : Text(winrt::to_hstring(conflict.messageZh));
            require(false, message.c_str());
        }
        next.SetNamedValue(L"QuickReminderHotkey",str(shortcut.label));
        bool bound = binding.active();
        if (server.media && !testPipe()) binding.change(std::move(shortcut));
        try { saveSettings(next); }
        catch (...) {
            binding.change(bound ? Shortcut::parse(field(config,L"QuickReminderHotkey")) : Shortcut{});
            throw;
        }
        config = next;
        {
            std::scoped_lock lock(server.hotkeyLock);
            server.desiredQuickHotkey = nextQuick;
        }
        const auto report = applyHotkeysOnHost(server, window, islandCfg, nextQuick, true);
        if (!report.allSucceeded) recordHotkeyApplyReport(server, report);
        return false;
    }
    if (Sounds::change(next,command,value)) {
        saveSettings(next);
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
    } else if (command==L"toggleAutoStart") {
        reconcileAutoStartFromSystem(false, true);
        bool target = !config.GetNamedBoolean(L"AutoStart",false);
        if (!testPipe()) {
            wchar_t exe[32768]{};
            GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
            require(writeAutoStart(target, exe), L"开机自启写入失败");
        }
        next.SetNamedValue(L"AutoStart",flag(target));
    } else {
        auto key = field(value,L"key");
        auto data = value.Lookup(L"value");
        if (key==L"ProgressBarThumbSelection") {
            require(data && data.ValueType()==JsonValueType::String, L"滑块样式参数类型错误");
            const auto shape = data.GetString();
            const bool thumbEnabled = shape!=L"None";
            Object layout;
            if (auto existing = next.TryLookup(L"MusicCustomLayout"); existing && existing.ValueType()==JsonValueType::Object) {
                layout = existing.GetObject();
            } else if (auto fallback = base.TryLookup(L"MusicCustomLayout"); fallback && fallback.ValueType()==JsonValueType::Object) {
                layout = Object::Parse(fallback.Stringify());
                next.SetNamedValue(L"MusicCustomLayout", layout);
            } else {
                next.SetNamedValue(L"MusicCustomLayout", layout);
            }
            if (thumbEnabled) {
                validateProgress(L"ProgressBarThumb",shape);
                next.SetNamedValue(L"ProgressBarThumb",data);
                layout.SetNamedValue(L"thumbStyle",data);
            }
            layout.SetNamedValue(L"thumbEnabled",flag(thumbEnabled));
            key = L"ProgressBarThumbEnabled";
            data = flag(thumbEnabled);
        }
        bool motion = key.starts_with(L"Motion") || key.starts_with(L"Spring");
        bool capNull = key==L"CapsuleCornerRadius" && data.ValueType()==JsonValueType::Null;
        require(motion || capNull || key==L"IslandModuleOrder" || (key!=L"SoundLibraryVersion" && base.HasKey(key) && base.Lookup(key).ValueType()==data.ValueType()),L"不支持的设置或类型错误");
        if (key==L"IslandModuleOrder") {
            if (data.ValueType() == JsonValueType::Null) {
                // Canonical default: null
            } else if (data.ValueType() == JsonValueType::Array) {
                validateOrder(data.GetArray());
            } else {
                require(false, L"模块排序参数无效");
            }
        }
        else if (key==L"PlayerResponseMode") require(data.GetString()==L"All" || data.GetString()==L"Selected",L"播放器响应范围无效");
        else if (key==L"SelectedSources" || key==L"IgnoredSources" || key==L"LocalFolders") {
            data = mediaList(key,data.GetArray());
            if (key==L"LocalFolders") next.SetNamedValue(L"LocalFoldersConfigured",flag(true));
        }
        else if (key==L"Display") data = str(clean(Text(data.GetString()),256));
        else if (key==L"MultiMonitor") {
            require(data.ValueType() == JsonValueType::Object, L"多屏配置必须为对象");
            auto mm = data.GetObject();
            bool validMode = true;
            if (auto rm = mm.TryLookup(L"routingMode"); rm) {
                require(rm.ValueType() == JsonValueType::String, L"多屏路由模式无效");
                multi_monitor::routingModeFromString(field(mm, L"routingMode", L""), &validMode);
                require(validMode, L"多屏路由模式无效");
            }
            if (auto en = mm.TryLookup(L"enabled"); en) require(en.ValueType() == JsonValueType::Boolean, L"多屏开关参数无效");
            if (auto pm = mm.TryLookup(L"perMonitorFullscreenHide"); pm) require(pm.ValueType() == JsonValueType::Boolean, L"逐屏全屏隐藏参数无效");
            data = normalizeMultiMonitorJson(mm);
        }
        else if (key==L"IslandHotkeys") {
            require(data.ValueType() == JsonValueType::Object, L"全局热键配置必须为对象");
            hotkey_engine::HotkeyConfigMap parsedHotkeys;
            Text hotkeyErr;
            require(parseIslandHotkeysObject(data.GetObject(), hotkeyConfigFromSettings(config), parsedHotkeys, hotkeyErr),
                    hotkeyErr.empty() ? L"全局热键配置无效" : hotkeyErr.c_str());
            const auto validation = hotkey_engine::validateBindings(
                parsedHotkeys, winrt::to_string(field(config, L"QuickReminderHotkey")));
            if (!validation.ok) {
                Text message = validation.messageZh.empty()
                    ? Text(L"全局热键配置无效")
                    : Text(winrt::to_hstring(validation.messageZh));
                require(false, message.c_str());
            }
            data = hotkeyConfigToJson(validation.canonicalConfig);
        }
        else if (key==L"PluginCards") {
            require(data.ValueType() == JsonValueType::Object, L"插件卡片配置必须为对象");
            data = normalizePluginCardsJson(data.GetObject(), true);
        }
        else if (key==L"TransportTheme") data = str(transportTheme(data.GetString()));
        else if (key==L"MusicExpandedLayout") {
            auto ml = data.GetString();
            require(ml==L"Console" || ml==L"SideBySide" || ml==L"Separated" || ml==L"LyricFocus" || ml==L"LyricRight" || ml==L"Immersive",L"音乐展开布局无效");
        } else if (key==L"MusicCardMode") {
            auto mm = data.GetString();
            require(mm==L"Split" || mm==L"LyricsOnly" || mm==L"PlayerOnly",L"音乐卡片模式无效");
        } else if (key==L"ClassicCapsuleMaterial" || key==L"IslandMaterial" || key==L"MiniMaterial" || key==L"MiniExpandedMaterial" || key==L"PopupMaterial") {
            auto mat = data.GetString();
            require(mat==L"LiquidGlass" || mat==L"MonetFrost" || mat==L"MonetGlass" || mat==L"MonetBlur" || mat==L"ColorCard" || mat==L"SolidDark" || mat==L"SolidLight" ||
                    mat==L"Obsidian" || mat==L"SmokedCrystal" || mat==L"LightField" || mat==L"AcrylicClassic" || mat==L"Acrylic" || mat==L"Glass" ||
                    mat==L"Luminous" || mat==L"LuminousGlass" || mat==L"Mica" || mat==L"MicaAlt",L"材质选项无效");
        } else if (key==L"IslandColorSource") {
            auto src = data.GetString();
            require(src==L"Content" || src==L"System" || src==L"Custom",L"颜色来源无效");
        } else if (key==L"LyricWordMotion") {
            const auto mode = data.GetString();
            require(mode==L"None" || mode==L"Bounce" || mode==L"Wave" || mode==L"Pop" || mode==L"Flip" ||
                    mode==L"Swing" || mode==L"Glow" || mode==L"Stretch" || mode==L"Kick" || mode==L"Tilt" || mode==L"Squeeze" || mode==L"Drop" || mode==L"Shake" || mode==L"Typewriter" || mode==L"JumpIn" || mode==L"WipeIn" || mode==L"FadeIn",L"逐字动效无效");
        } else if (key==L"LyricTransition") {
            const auto mode = data.GetString();
            require(mode==L"Slide" || mode==L"Scatter" || mode==L"Ink" || mode==L"Flip" ||
                    mode==L"Curtain" || mode==L"Wave" || mode==L"Zoom" || mode==L"Comet", L"歌词切换样式无效");
        } else if (key==L"MusicGlowMode") {
            auto gm = data.GetString();
            require(gm==L"Breath" || gm==L"Rhythm",L"光晕模式无效");
        } else if (key==L"AcrylicCardFrost" || key==L"AcrylicCardOpacity" || key==L"AcrylicCapsuleFrost" || key==L"AcrylicCapsuleOpacity") {
            require(data.GetNumber()>=0 && data.GetNumber()<=100,L"亚克力参数须在 0 和 100 之间");
        } else if (key==L"IslandFontFamily") {
            data = str(clean(Text(data.GetString()),128));
        }
        else if (key==L"MusicCustomLayout") validateLayout(data.GetObject());
        else if (key==L"IslandSizeMode") {
            // 已移除迷你胶囊，统一收敛为标准灵动岛 Classic（兼容旧配置文件）
            data = str(L"Classic");
        }
        else if (key==L"HiddenDisplay") {
            auto hd = data.GetString();
            if (hd==L"Mini") data = str(L"Strip");
            else require(hd==L"None" || hd==L"Strip",L"隐藏样式无效");
        }
        else if (key==L"CapsuleCornerRadius") {
            if (data.ValueType()==JsonValueType::Null) data = num(21.);
            else require(data.GetNumber()>=8 && data.GetNumber()<=32,L"胶囊圆角须在 8 和 32 之间");
        }
        else if (key==L"AutoStart") {
            if (!testPipe()) {
                wchar_t exe[32768]{};
                GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
                require(writeAutoStart(data.GetBoolean(), exe), L"开机自启写入失败");
            }
        }
        else if (key==L"dockMode") {
            auto dm = data.GetString();
            require(dm==L"Top" || dm==L"Side" || dm==L"Taskbar",L"停靠模式无效");
            next.SetNamedValue(L"TaskbarModeEnabled",flag(dm==L"Taskbar"));
            if (dm==L"Side") {
                next.SetNamedValue(L"dragToSideDock",flag(true));
                next.SetNamedValue(L"Floating",flag(false));
            }
        } else if (key==L"dragToSideDock") {
            bool on = data.GetBoolean();
            if (on) {
                // 沿屏边拖拽吸附与自由浮动严格互斥
                next.SetNamedValue(L"Floating",flag(false));
            } else if (field(next,L"dockMode",L"Top")==L"Side") {
                next.SetNamedValue(L"dockMode",str(L"Top"));
            }
        } else if (key==L"Floating") {
            bool on = data.GetBoolean();
            if (on) {
                // 开启自由浮动时自动关闭沿屏边拖拽吸附，并回归顶部灵动岛
                next.SetNamedValue(L"dragToSideDock",flag(false));
                if (field(next,L"dockMode",L"Top")==L"Side") {
                    next.SetNamedValue(L"dockMode",str(L"Top"));
                }
            }
        } else if (key==L"TaskbarModeEnabled") {
            bool on = data.GetBoolean();
            next.SetNamedValue(L"dockMode",str(on ? L"Taskbar" : (field(next,L"dockMode",L"Top")==L"Taskbar" ? L"Top" : field(next,L"dockMode",L"Top"))));
        } else if (key==L"sideDock" || key==L"taskbar" || key==L"idleFallback") {
            // 有界递归合并局部对象字段，保留未传出的缺省及兄弟子字段（如 taskbar.noLyricDisplay）
            auto existing = next.GetNamedObject(key, Object{});
            auto incoming = data.GetObject();
            mergeJsonObjectDeep(existing, incoming, 0);
            if (key==L"taskbar") {
                if (auto am = existing.TryLookup(L"alignMode"); am && am.ValueType()==JsonValueType::String) {
                    auto ams = am.GetString();
                    require(ams==L"Free" || ams==L"Auto" || ams==L"Left" || ams==L"Right", L"任务栏停靠方式无效");
                    next.SetNamedValue(L"TaskbarDockAlign", am);
                }
                if (auto pp = existing.TryLookup(L"positionPct"); pp && pp.ValueType()==JsonValueType::Number) {
                    require(std::isfinite(pp.GetNumber()) && pp.GetNumber()>=0 && pp.GetNumber()<=100, L"任务栏位置须在 0 和 100 之间");
                    next.SetNamedValue(L"TaskbarPosition", pp);
                }
            }
            data = existing;
        }
        else if (key==L"TaskbarStyle") require(data.GetString()==L"Transparent" || data.GetString()==L"Pill",L"任务栏外观无效");
        else if (key==L"TaskbarDockAlign") {
            require(data.GetString()==L"Free" || data.GetString()==L"Auto" || data.GetString()==L"Left" || data.GetString()==L"Right",L"任务栏停靠方式无效");
            auto tb = next.GetNamedObject(L"taskbar", Object{});
            tb.SetNamedValue(L"alignMode", data);
            next.SetNamedValue(L"taskbar", tb);
        }
        else if (key==L"TaskbarPosition") {
            require(data.GetNumber()>=0 && data.GetNumber()<=100,L"任务栏位置须在 0 和 100 之间");
            next.SetNamedValue(L"TaskbarDockAlign",str(L"Free"));
            auto tb = next.GetNamedObject(L"taskbar", Object{});
            tb.SetNamedValue(L"positionPct", data);
            tb.SetNamedValue(L"alignMode", str(L"Free"));
            next.SetNamedValue(L"taskbar", tb);
        } else if (key==L"TaskbarWidth") require(data.GetNumber()>=220 && data.GetNumber()<=640,L"任务栏宽度须在 220 和 640 之间");
        else if (key==L"DesktopWidgetSizes") {
            require(data.ValueType()==JsonValueType::Object, L"组件尺寸映射必须为对象");
            auto existing = next.GetNamedObject(L"DesktopWidgetSizes", Object{});
            for (const auto& kv : data.GetObject()) {
                require(kv.Value().ValueType()==JsonValueType::String, L"组件尺寸值必须为字符串");
                existing.SetNamedValue(kv.Key(), kv.Value());
            }
            data = existing;
        }
        else if (key==L"DesktopWidgetGlass") {
            require(data.ValueType()==JsonValueType::Object, L"光学玻璃设置必须为对象");
            auto existing = next.GetNamedObject(L"DesktopWidgetGlass", Object{});
            for (const auto& kv : data.GetObject()) {
                const auto k = kv.Key();
                const auto v = kv.Value();
                if (k == L"backdropMode") {
                    require(v.ValueType()==JsonValueType::String, L"背景采样模式必须为字符串");
                    const auto m = v.GetString();
                    require(m == L"wallpaper" || m == L"live", L"背景采样模式无效");
                    existing.SetNamedValue(k, v);
                } else if (k == L"borderEnabled" || k == L"pauseOnOccluded") {
                    require(v.ValueType()==JsonValueType::Boolean, L"光学玻璃开关必须为布尔值");
                    existing.SetNamedValue(k, v);
                } else if (k == L"refraction" || k == L"dispersion" || k == L"blur" || k == L"tintStrength") {
                    require(v.ValueType()==JsonValueType::Number && std::isfinite(v.GetNumber()), L"光学玻璃参数必须为数字");
                    existing.SetNamedValue(k, num(std::clamp(v.GetNumber(), 0.0, 1.0)));
                } else if (k == L"saturation") {
                    require(v.ValueType()==JsonValueType::Number && std::isfinite(v.GetNumber()), L"背景饱和度必须为数字");
                    existing.SetNamedValue(k, num(std::clamp(v.GetNumber(), 0.0, 2.0)));
                } else if (k == L"specularAngle") {
                    require(v.ValueType()==JsonValueType::Number && std::isfinite(v.GetNumber()), L"高光角度必须为数字");
                    existing.SetNamedValue(k, num(std::clamp(v.GetNumber(), 0.0, 360.0)));
                } else if (k == L"liveCaptureFps") {
                    require(v.ValueType()==JsonValueType::Number && std::isfinite(v.GetNumber()), L"实时采样帧率必须为数字");
                    existing.SetNamedValue(k, num(std::clamp(std::round(v.GetNumber()), 15.0, 60.0)));
                } else if (k == L"cornerPreset") {
                    require(v.ValueType()==JsonValueType::String, L"圆角档位必须为字符串");
                    const auto p = v.GetString();
                    require(p == L"small" || p == L"medium" || p == L"large", L"圆角档位无效");
                    existing.SetNamedValue(k, v);
                } else if (k == L"widgetTheme") {
                    require(v.ValueType()==JsonValueType::String, L"小组件主题必须为字符串");
                    const auto wt = v.GetString();
                    require(wt == L"default" || wt == L"macos", L"小组件主题无效");
                    existing.SetNamedValue(k, v);
                } else if (k == L"marginLeft" || k == L"marginTop" || k == L"marginRight" || k == L"marginBottom") {
                    require(v.ValueType()==JsonValueType::Number && std::isfinite(v.GetNumber()), L"桌面安全边距必须为数字");
                    existing.SetNamedValue(k, num(std::clamp(std::round(v.GetNumber()), 0.0, 160.0)));
                } else if (k == L"customFontFamily") {
                    require(v.ValueType()==JsonValueType::String, L"自定义字体名称必须为字符串");
                    existing.SetNamedValue(k, str(clean(Text(v.GetString()), 80)));
                }
            }
            data = existing;
        }
        else if (key==L"SystemStateHintPlacement") require(data.GetString()==L"Island" || data.GetString()==L"Bottom",L"系统状态提示位置无效");
        else if (key==L"ProgressBarThumb" || key==L"ProgressBarStyle") validateProgress(key,data.GetString());
        else if (key==L"MotionCurve") {
            curveOf(data);
            next.GetNamedObject(L"Motion").SetNamedValue(L"Curve",data);
            if (next.HasKey(L"MotionCurve")) next.Remove(L"MotionCurve");
        } else if (key==L"MotionLock") {
            require(data.ValueType()==JsonValueType::Boolean, L"动画锁定参数必须为布尔值");
            next.GetNamedObject(L"Motion").SetNamedValue(L"Lock", data);
            if (next.HasKey(L"MotionLock")) next.Remove(L"MotionLock");
        } else if (key==L"Motion") {
            require(data.ValueType()==JsonValueType::Object, L"动画配置必须为对象");
            auto patch = data.GetObject();
            Object options;
            if (auto existing = next.TryLookup(L"Motion"); existing && existing.ValueType()==JsonValueType::Object) {
                options = existing.GetObject();
            } else {
                options = Object::Parse(base.Lookup(L"Motion").Stringify());
                next.SetNamedValue(L"Motion", options);
            }
            const struct { View name; settings_merge::NumericRange range; } motionRanges[]{
                {L"Radius", settings_merge::bounds::kMotionRadius},
                {L"Duration", settings_merge::bounds::kMotionDuration},
                {L"CollapseDuration", settings_merge::bounds::kMotionCollapseDuration},
                {L"Gap", settings_merge::bounds::kMotionGap},
            };
            for (const auto& item : motionRanges) {
                if (auto v = patch.TryLookup(item.name); v) {
                    require(v.ValueType()==JsonValueType::Number && settings_merge::bounds::inRange(v.GetNumber(), item.range), L"动画参数无效");
                    options.SetNamedValue(item.name, v);
                }
            }
            if (auto v = patch.TryLookup(L"Lock"); v) {
                require(v.ValueType()==JsonValueType::Boolean, L"动画锁定参数必须为布尔值");
                options.SetNamedValue(L"Lock", v);
            }
            if (auto v = patch.TryLookup(L"Curve"); v) {
                curveOf(v);
                options.SetNamedValue(L"Curve", v);
            }
            if (auto sp = patch.TryLookup(L"Spring"); sp) {
                require(sp.ValueType()==JsonValueType::Object, L"弹簧参数必须为对象");
                auto spPatch = sp.GetObject();
                Object spring;
                if (auto existingSp = options.TryLookup(L"Spring"); existingSp && existingSp.ValueType()==JsonValueType::Object) {
                    spring = existingSp.GetObject();
                } else {
                    options.SetNamedValue(L"Spring", spring);
                }
                const struct { View name; settings_merge::NumericRange range; } springRanges[]{
                    {L"Stiffness", settings_merge::bounds::kSpringStiffness},
                    {L"Damping", settings_merge::bounds::kSpringDamping},
                    {L"Mass", settings_merge::bounds::kSpringMass},
                };
                for (const auto& item : springRanges) {
                    if (auto sv = spPatch.TryLookup(item.name); sv) {
                        require(sv.ValueType()==JsonValueType::Number && settings_merge::bounds::inRange(sv.GetNumber(), item.range), L"弹簧参数无效");
                        spring.SetNamedValue(item.name, sv);
                    }
                }
            }
        } else if (motion) {
            const struct { View name; double low,high; } ranges[]{
                {L"MotionRadius",8,48},{L"MotionDuration",250,1200},{L"MotionCollapseDuration",150,700},
                {L"MotionGap",0,24},
                {L"SpringStiffness",100,1000},{L"SpringMass",0.3,2},{L"SpringDamping",10,80}};
            auto match = std::ranges::find_if(ranges,[&](auto& item){return item.name==key;});
            require(match!=std::end(ranges) && std::isfinite(data.GetNumber()) && data.GetNumber()>=match->low && data.GetNumber()<=match->high,L"动画参数无效");
            auto options = next.GetNamedObject(L"Motion");
            if (key.starts_with(L"Spring")) {
                auto spring = options.GetNamedObject(L"Spring",Object{});
                spring.SetNamedValue(key.substr(6),data);
                options.SetNamedValue(L"Spring",spring);
            } else options.SetNamedValue(key.substr(6),data);
            if (next.HasKey(key)) next.Remove(key);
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
        } else if (key==L"CenterX") require(settings_merge::bounds::inRange(data.GetNumber(), settings_merge::bounds::kCenterX),L"无效位置");
        else if (key==L"TopFraction") require(settings_merge::bounds::inRange(data.GetNumber(), settings_merge::bounds::kTopFraction),L"无效位置");
        else if (key==L"IslandTopGap") require(settings_merge::bounds::inRange(data.GetNumber(), settings_merge::bounds::kIslandTopGap),L"无效间距");
        else if (key==L"IslandOpacity") require(settings_merge::bounds::inRange(data.GetNumber(), settings_merge::bounds::kIslandOpacity),L"无效透明度");
        else if (key==L"FontSize") require(settings_merge::bounds::inRange(data.GetNumber(), settings_merge::bounds::kFontSize),L"无效字号");
        else if (key==L"CompactWidth") require(settings_merge::bounds::inRange(data.GetNumber(), settings_merge::bounds::kCompactWidth),L"胶囊宽度须在 180 和 420 之间");
        else if (key==L"AutoCompactMaxWidth") require(settings_merge::bounds::inRange(data.GetNumber(), settings_merge::bounds::kAutoCompactMaxWidth),L"自适应宽度上限须在 260 和 600 之间");
        else if (key==L"OffsetMilliseconds") require(std::isfinite(data.GetNumber()) && std::abs(data.GetNumber())<=10000,L"偏移量须在 -10000 和 10000 之间");
        else if (key==L"FileShelfMaxItems") require(std::isfinite(data.GetNumber()) && data.GetNumber()>=FileShelf::kMinItems && data.GetNumber()<=FileShelf::kMaxItems,L"暂存架上限须在 5 和 100 之间");
        else if (key==L"FileShelfTtlHours") require(std::isfinite(data.GetNumber()) && data.GetNumber()>=FileShelf::kMinTtlHours && data.GetNumber()<=FileShelf::kMaxTtlHours,L"暂存架过期时长须在 0 和 720 小时之间");
        else if (key==L"ClipboardMaxItems") require(std::isfinite(data.GetNumber()) && data.GetNumber()>=ClipboardHistory::kMinItems && data.GetNumber()<=ClipboardHistory::kMaxItems,L"剪贴板条数上限须在 5 和 200 之间");
        else if (key==L"ClipboardMaxItemBytes") require(std::isfinite(data.GetNumber()) && data.GetNumber()>=ClipboardHistory::kMinItemBytes && data.GetNumber()<=ClipboardHistory::kMaxItemBytes,L"单条剪贴板大小须在 1024 和 262144 字节之间");
        else if (key==L"ClipboardIgnoredProcesses") {
            require(data.ValueType()==JsonValueType::Array && data.GetArray().Size()<=clipboard_core::kMaxIgnoredProcesses,L"剪贴板黑名单进程数量不能超过 64 项");
            for (const auto& item : data.GetArray()) {
                require(item.ValueType()==JsonValueType::String && item.GetString().size()<=128,L"剪贴板黑名单进程名无效");
            }
        }
        else if (key==L"NotificationInboxMaxItems") require(std::isfinite(data.GetNumber()) && data.GetNumber()>=NotificationInbox::kMinItems && data.GetNumber()<=NotificationInbox::kMaxItems,L"收件箱上限须在 10 和 200 之间");
        if (!motion) next.SetNamedValue(key,data);
        // Only the center's explicit motion toggle updates both fields. A plain
        // Animation update from other clients must preserve user opt-outs.
        if (key==L"Animation" && value.GetNamedBoolean(L"syncReducedMotion", false)) {
            next.SetNamedValue(L"ReduceMotionEnabled", flag(!data.GetBoolean()));
        }
        Object layout;
        if (auto existingLayout = next.TryLookup(L"MusicCustomLayout"); existingLayout && existingLayout.ValueType()==JsonValueType::Object) {
            layout = existingLayout.GetObject();
        } else if (auto fallbackLayout = base.TryLookup(L"MusicCustomLayout"); fallbackLayout && fallbackLayout.ValueType()==JsonValueType::Object) {
            layout = Object::Parse(fallbackLayout.Stringify());
            next.SetNamedValue(L"MusicCustomLayout", layout);
        } else {
            next.SetNamedValue(L"MusicCustomLayout", layout);
        }
        constexpr std::pair<View,View> styles[]{{L"TransportTheme",L"transportTheme"},{L"ProgressBarStyle",L"barStyle"},{L"ProgressBarThumb",L"thumbStyle"},
            {L"ProgressBarThumbEnabled",L"thumbEnabled"},{L"ProgressBarThumbSpin",L"thumbSpin"}};
        for (auto [setting,member] : styles) {
            if (key==setting) layout.SetNamedValue(member,data);
            if (key==L"MusicCustomLayout" && layout.GetNamedBoolean(L"enabled"))
                next.SetNamedValue(setting,setting==L"TransportTheme" ? str(transportTheme(field(layout,member))) : layout.Lookup(member));
        }
        // 仅总开关联动全部子开关；直接 update 任一子开关时只更新该子键自身
        if (key==L"SystemStateHintsEnabled") {
            constexpr View subKeys[]{L"CapsLockHintEnabled",L"NumLockHintEnabled",L"MicrophoneMuteHintEnabled",L"TouchpadHintEnabled"};
            for (auto sub : subKeys) next.SetNamedValue(sub,data);
        }
        if (key==L"IslandHotkeys") next.SetNamedValue(L"IslandHotkeys", data);
        // 双端 IM 开关契约对齐：扁平 *MessageHintsEnabled 开关与嵌套 ImAggregator 对象双向同步，
        // 确保运行时立即生效且重启后按 ImAggregator 优先读取时不回退。
        if (key==L"WeChatMessageHintsEnabled" || key==L"WeComMessageHintsEnabled" ||
            key==L"FeishuMessageHintsEnabled" || key==L"DingTalkMessageHintsEnabled") {
            auto imCfg = imConfigFromSettings(next);
            im::syncFlatImToggle(imCfg, key, data.GetBoolean());
            imCfg.normalize();
            next.SetNamedValue(L"ImAggregator", imConfigToJson(imCfg));
        } else if (key==L"ImAggregator") {
            auto imCfg = imConfigFromSettings(next);
            imCfg.normalize();
            next.SetNamedValue(L"ImAggregator", imConfigToJson(imCfg));
            next.SetNamedValue(L"WeChatMessageHintsEnabled", flag(imCfg.wechat));
            next.SetNamedValue(L"WeComMessageHintsEnabled", flag(imCfg.wecom));
            next.SetNamedValue(L"FeishuMessageHintsEnabled", flag(imCfg.feishu));
            next.SetNamedValue(L"DingTalkMessageHintsEnabled", flag(imCfg.dingtalk));
        }
    }
    bool resetRules = next.GetNamedBoolean(L"AppEntryRemindersEnabled")!=config.GetNamedBoolean(L"AppEntryRemindersEnabled") ||
        next.GetNamedBoolean(L"AppUsageRemindersEnabled")!=config.GetNamedBoolean(L"AppUsageRemindersEnabled") ||
        next.GetNamedBoolean(L"PauseNotifications")!=config.GetNamedBoolean(L"PauseNotifications");
    if (resetRules) automation.flush();
    const bool islandHotkeysUpdate = command==L"update" && field(value,L"key")==L"IslandHotkeys";
    const auto prevHotkeys = islandHotkeysUpdate ? hotkeyConfigFromSettings(config) : hotkey_engine::HotkeyConfigMap{};
    const std::string quickHotkey = islandHotkeysUpdate
        ? winrt::to_string(field(config, L"QuickReminderHotkey"))
        : std::string{};
    if (islandHotkeysUpdate) {
        const auto nextHotkeys = hotkeyConfigFromSettings(next);
        const auto report = applyHotkeysOnHost(server, window, nextHotkeys, quickHotkey, true);
        if (!report.allSucceeded) {
            recordHotkeyApplyReport(server, report);
            Text message = report.messageZh.empty()
                ? Text(L"全局热键应用失败")
                : Text(winrt::to_hstring(report.messageZh));
            require(false, message.c_str());
        }
        {
            std::scoped_lock lock(server.hotkeyLock);
            server.desiredHotkeys = nextHotkeys;
            server.desiredQuickHotkey = quickHotkey;
        }
    }
    try {
        saveSettings(next);
    } catch (...) {
        if (islandHotkeysUpdate) {
            applyHotkeysOnHost(server, window, prevHotkeys, quickHotkey, false);
        }
        throw;
    }
    if (noticeKind==L"osdPreview" && field(config,L"SystemStateHintPlacement")!=field(next,L"SystemStateHintPlacement")) noticeUntil = 0;
    auto setting = field(value,L"key");
    constexpr View osdHintKeys[]{L"SystemStateHintsEnabled",L"CapsLockHintEnabled",L"NumLockHintEnabled",L"MicrophoneMuteHintEnabled",L"TouchpadHintEnabled"};
    if (std::ranges::find(osdHintKeys,setting)!=std::end(osdHintKeys)) {
        // 子开关变更同样结束旧 OSD 预览并重置节流，下一拍按新开关立即重采
        if (noticeKind==L"osdPreview") noticeUntil = 0;
        system.next = 0;
    }
    if ((setting.starts_with(L"Notification") && !setting.starts_with(L"NotificationHistory") && !setting.starts_with(L"NotificationInbox")) || next.GetNamedBoolean(L"NotificationsEnabled")!=config.GetNamedBoolean(L"NotificationsEnabled") ||
        next.GetNamedBoolean(L"PauseNotifications")!=config.GetNamedBoolean(L"PauseNotifications")) {
        notifications.stop();
        if (noticeKind==L"notice" || noticeKind==L"notificationPreview") noticeUntil = 0;
    }
    if (setting==L"DeviceRemindersEnabled" || setting==L"TodoRemindersEnabled" || setting==L"NotificationsEnabled") sounds.poll(false);
    if (setting==L"MediaEnabled" || setting==L"SelectedSources" || setting==L"IgnoredSources" || setting==L"PlayerResponseMode" || setting==L"BrowserMediaEnabled" || setting==L"LocalFolders" || setting==L"OnlineSongInfo" || setting==L"NeteaseCdpPort") {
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
    {
        auto safeN = [&](std::wstring_view k, double def) {
            auto v = config.TryLookup(k);
            return (v && v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber())) ? v.GetNumber() : def;
        };
        auto safeB = [&](std::wstring_view k, bool def) {
            auto v = config.TryLookup(k);
            return (v && v.ValueType() == JsonValueType::Boolean) ? v.GetBoolean() : def;
        };
        std::vector<Text> clipIgnored;
        if (auto pv = config.TryLookup(L"ClipboardIgnoredProcesses"); pv && pv.ValueType() == JsonValueType::Array) {
            for (const auto& item : pv.GetArray()) {
                if (item.ValueType() == JsonValueType::String) clipIgnored.push_back(Text(item.GetString()));
            }
        }
        fileShelf.configure(
            FileShelf::clampMaxItems(safeN(L"FileShelfMaxItems", 24.)),
            FileShelf::clampTtlHours(safeN(L"FileShelfTtlHours", 0.)),
            safeB(L"FileShelfAutoClearAfterDrag", false));
        clipboardHistory.configure(
            ClipboardHistory::clampMaxItems(safeN(L"ClipboardMaxItems", 50.)),
            ClipboardHistory::clampMaxItemBytes(safeN(L"ClipboardMaxItemBytes", 65536.)),
            safeB(L"ClipboardExcludeSensitive", true),
            clipIgnored);
        server.clipboardEnabled.store(safeB(L"ClipboardHistoryEnabled", false), std::memory_order_relaxed);
        server.fileShelfEnabled.store(safeB(L"FileShelfEnabled", true), std::memory_order_relaxed);
        notificationInbox.setMaxItems(NotificationInbox::clampMaxItems(safeN(L"NotificationInboxMaxItems", 80.)));
    }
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
    if (setting == L"PluginCards") {
        configurePluginCards();
        pluginCards.refresh(GetTickCount64(), true);
    }
    if (setting == L"ImAggregator" || setting == L"WeChatMessageHintsEnabled" ||
        setting == L"WeComMessageHintsEnabled" || setting == L"FeishuMessageHintsEnabled" ||
        setting == L"DingTalkMessageHintsEnabled") {
        imAggregator.configure(imConfigFromSettings(config));
    }
    return true;
}

void Model::configurePluginCards() {
    auto pcRaw = config.TryLookup(L"PluginCards");
    auto cfg = parsePluginCardsConfigSafe(pcRaw && pcRaw.ValueType() == JsonValueType::Object ? pcRaw.GetObject() : Object{}, false);
    const Path defaultDir = directory.empty() ? Path{} : (directory / L"PluginCards");
    pluginCards.configure(defaultDir, cfg);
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

bool Model::reconcileAutoStartFromSystem(bool persistIfDrifted, bool force) {
    if (testPipe()) return false;
    const ULONGLONG now = GetTickCount64();
    if (!force && lastAutoStartSyncTick != 0 && now >= lastAutoStartSyncTick && (now - lastAutoStartSyncTick) < 2000ULL) {
        return false;
    }
    lastAutoStartSyncTick = now;

    wchar_t exe[32768]{};
    const DWORD len = GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    const std::string expectedExe = (len > 0 && len < ARRAYSIZE(exe))
        ? wideToUtf8Model(std::wstring_view(exe, len))
        : std::string{};
    const auto snapshot = readAutoStartRegistrySnapshot();
    const bool configured = config.GetNamedBoolean(L"AutoStart", false);
    const auto reconciled = autostart_sync::reconcileAutoStartState(
        configured, snapshot, expectedExe, invalidSettings);
    if (!reconciled.drifted) return false;

    config.SetNamedValue(L"AutoStart", flag(reconciled.effectiveEnabled));
    invalidateSettingsSnapshot();
    markStateChanged();
    if (persistIfDrifted && reconciled.shouldPersistConfig && !directory.empty()) {
        try { saveSettings(config); } catch (...) {}
    }
    return true;
}

void Model::activateFromSecondInstance() {
    enabled = true;
    server.manual.store(false, std::memory_order_relaxed);
    publish(true);
    if (server.wake.value) SetEvent(server.wake.value);
    if (!testPipe()) {
        try {
            showCenter(Object());
        } catch (...) {}
    }
}

void Model::showCenter(const Object& target) {
    auto page = field(target,L"page",field(config,L"ControlCenterStartPage"));
    auto action = field(target,L"action"), id = field(target,L"id");
    if (action == L"widgetConfigure") {
        auto list = config.GetNamedArray(L"DesktopWidgets",Array{});
        require(!id.empty() && locate(list,id)<list.Size(),L"组件已移除");
        page = L"widgets";
    } else if (!action.empty()) {
        require(action==L"todoEdit" && (id.empty() || locate(tasks.todos.items,id)<tasks.todos.items.Size()),L"目标不存在");
        page = L"todos";
    }
    startCenter(false);
    pendingPage = page;
    pendingAction = action.empty() ? Object{nullptr} : target;
    ++pendingId;
}

void Model::startCenter(bool warm) {
    if (!child.value || WaitForSingleObject(child.value,0)!=WAIT_TIMEOUT) {
        require(std::filesystem::is_regular_file(center),L"缺少 LyricIsland.Center.exe");
        if (child.value) { CloseHandle(child.value); child.value = nullptr; }
        if (!testPipe() && !childJob.value) {
            HANDLE job = CreateJobObjectW(nullptr, nullptr);
            if (job) {
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
                jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
                if (SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli))) {
                    childJob.value = job;
                } else {
                    CloseHandle(job);
                }
            }
        }
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION info{};
        auto command = L"\""+center.wstring()+L"\"";
        if (warm) command+=L" --warm";
        auto block = centerEnvironment(server);
        const DWORD flags = DETACHED_PROCESS | CREATE_UNICODE_ENVIRONMENT | (childJob.value ? CREATE_SUSPENDED : 0);
        require(CreateProcessW(center.c_str(),command.data(),nullptr,nullptr,FALSE,flags,
            block.data(),center.parent_path().c_str(),&startup,&info)!=FALSE,L"无法打开控制中心");
        if (childJob.value) {
            // 将控制中心及其派生的 --desktop-host / --lyrics-worker 全部纳入主进程内核 Job 树：
            // 无论正常退出还是任务管理器强杀 LyricIsland.exe，整个子进程树均由内核瞬间清理零残留
            AssignProcessToJobObject(childJob.value, info.hProcess);
            ResumeThread(info.hThread);
        }
        CloseHandle(info.hThread);
        child.value = info.hProcess;
    }
}

bool Model::allowAlerts() const {
    fullscreen::RuntimeGateInput gate{};
    gate.enabled = enabled;
    gate.manualHidden = server.manual.load();
    gate.sessionLocked = server.locked.load();
    gate.suppressedByFullscreen = server.fullscreenSuppressed.load();
    gate.pauseNotifications = config.GetNamedBoolean(L"PauseNotifications");
    return fullscreen::allowAlerts(gate);
}

bool Model::testPipe() const {
    return server.name.starts_with(L"LyricIsland.Settings.test.");
}

void Model::track(View kind,const Activity& card,bool allowRecord) {
    if (!allowAlerts()) return;
    if (deliveries.size()>=16) deliveries.pop_front();
    presenting = ++sequence;
    deliveries.push_back({presenting,Text(kind),card,allowRecord && config.GetNamedBoolean(L"NotificationHistoryEnabled")});
}

static Object widgetOptions(const Object& item) {
    auto options = item.TryLookup(L"config");
    return options && options.ValueType()==JsonValueType::Object ? options.GetObject() : Object{};
}

void Model::refreshWidgetSources() {
    const auto primary = weatherCity();
    weather.select(primary);
    desktopGpu = desktopDisk = desktopNet = desktopAudio = desktopBattery = false;
    std::vector<Text> cities;
    if (config.GetNamedBoolean(L"WidgetSystemEnabled",true)) {
        for (auto entry : config.GetNamedArray(L"DesktopWidgets",Array{})) {
            if (entry.ValueType() != JsonValueType::Object) continue;
            auto item = entry.GetObject();
            if (item.GetNamedBoolean(L"hidden",false)) continue;
            auto kind = field(item,L"kind");
            desktopGpu |= kind == L"system" || kind == L"System" || kind == L"systemPro";
            desktopDisk |= kind == L"diskSpeed" || kind == L"system" || kind == L"System";
            desktopNet |= kind == L"netSpeed";
            desktopAudio |= kind == L"volumeSlider";
            desktopBattery |= kind == L"battery" || kind == L"wireless";
            if (kind != L"weather" && kind != L"daylight") continue;
            auto city = field(widgetOptions(item),L"city");
            if (!city.empty() && city != primary) {
                cities.push_back(city);
                otherCities[city].select(city);
            }
        }
    }
    std::erase_if(otherCities,[&](const auto& pair){ return std::ranges::find(cities,pair.first)==cities.end(); });
}

Text Model::weatherCity() const {
    auto city = field(config,L"WeatherCity");
    if (!city.empty()) return city;
    for (auto key : {L"OverviewWidgets", L"DesktopWidgets"}) {
        for (auto entry : config.GetNamedArray(key,Array{})) {
            if (entry.ValueType() != JsonValueType::Object) continue;
            auto item = entry.GetObject();
            if (field(item,L"kind") != L"weather") continue;
            city = field(widgetOptions(item),L"city");
            if (!city.empty()) return city;
        }
    }
    return {};
}

static void applyLyricEffects(Activity& next, const Object& config) {
    next.wordHighlight = config.GetNamedBoolean(L"WordHighlight",true);
    next.lyricEmoji = config.GetNamedBoolean(L"LyricEmojiEnabled",false);
    next.lyricSnow = config.GetNamedBoolean(L"LyricSnowEnabled",false);
    next.lyricPetals = config.GetNamedBoolean(L"LyricPetalsEnabled",false);
    next.lyricStars = config.GetNamedBoolean(L"LyricStarsEnabled",false);
    const auto motionName = field(config,L"LyricWordMotion",L"None");
    using WM = Activity::WordMotion;
    next.wordMotion = motionName==L"Bounce" ? WM::Bounce : motionName==L"Wave" ? WM::Wave :
        motionName==L"Pop" ? WM::Pop : motionName==L"Flip" ? WM::Flip : motionName==L"Swing" ? WM::Swing :
        motionName==L"Glow" ? WM::Glow : motionName==L"Stretch" ? WM::Stretch :
        motionName==L"Kick" ? WM::Kick :
        motionName==L"Tilt" ? WM::Tilt :
        motionName==L"Squeeze" ? WM::Squeeze :
        motionName==L"Drop" ? WM::Drop :
        motionName==L"Shake" ? WM::Shake :
        motionName==L"Typewriter" ? WM::Typewriter :
        motionName==L"JumpIn" ? WM::JumpIn :
        motionName==L"WipeIn" ? WM::WipeIn :
        motionName==L"FadeIn" ? WM::FadeIn : WM::None;
    const auto transition = field(config,L"LyricTransition",L"Slide");
    using Transition = Activity::LyricTransition;
    next.lyricTransition = transition==L"Scatter" ? Transition::Scatter : transition==L"Ink" ? Transition::Ink :
        transition==L"Flip" ? Transition::Flip : transition==L"Curtain" ? Transition::Curtain :
        transition==L"Wave" ? Transition::Wave : transition==L"Zoom" ? Transition::Zoom :
        transition==L"Comet" ? Transition::Comet : Transition::Slide;
}

void Model::setWorkbenchVisible(bool visible) {
    visible = visible && workbenchEnabled() && enabled && !server.manual && !server.locked && !server.fullscreenSuppressed;
    if (workbenchVisible==visible) return;
    workbenchVisible = visible;
    nextWorkbenchSample = 0;
    if (!visible) {
        workbenchWorker.stop();
        workbenchReadings = {};
        workbenchCpuHistory.clear();
        workbenchMemHistory.clear();
        return;
    }
    auto initialized = std::make_shared<bool>(false);
    const bool fixture = testPipe();
    const bool readAudio=!fixture || environment(L"DOTISLE_TEST_WORKBENCH_READ_AUDIO")==L"1";
    workbenchWorker.start([readAudio](const workbench_audio::Request& request,const std::atomic<bool>& cancelled,workbench_audio::Snapshot& result) {
        if (cancelled.load()) return false;
        if (readAudio) workbench_audio::sample(request,cancelled,result);
        return !cancelled.load();
    },workbench_audio::coalesce,[initialized] { *initialized=SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); },
    [initialized] { if (*initialized) CoUninitialize(); });
    requestWorkbenchSample(GetTickCount64());
}

void Model::requestWorkbenchSample(ULONGLONG now) {
    if (!workbenchVisible || now<nextWorkbenchSample) return;
    nextWorkbenchSample = now+1000;
    workbench_audio::Request request;
    request.nowMs = now;
    request.hideSessionNames=testPipe();
    workbenchWorker.request(std::move(request));
}

bool Model::workbenchEnabled() const {
    if (!config.GetNamedBoolean(L"IslandKeepVisibleEnabled")) return false;
    const auto options = config.TryLookup(L"persistent");
    return !options || options.ValueType()!=JsonValueType::Object ||
        persistent::parseMode(field(options.GetObject(),L"mode",L"always_on"))!=persistent::Mode::ActiveOnly;
}

void Model::clearWorkbench() {
    setWorkbenchVisible(false);
    if (!workbenchActive) return;
    workbenchActive = false;
    workbenchClosedRequest = workbenchRequest;
    server.workbenchReply.store(nullptr);
    server.workbenchActionReply.store(nullptr);
    tasks.clearWorkbenchQuick();
    workbenchToken.clear();
    workbenchTimerId.clear();
    workbenchMeetingId.clear();
    workbenchMeetingAt = 0;
    workbenchSubmissions.clear();
    workbenchSnoozes.clear();
}

void Model::workbenchInput(const Settings::Input& event) {
    if (event.command==L"workbenchVisible") {
        setWorkbenchVisible(event.revision==1.);
        publish(false);
        return;
    }
    const bool submission = event.command==L"workbenchParse" || event.command==L"workbenchSave" || event.command==L"workbenchAdd";
    auto reply = std::make_shared<Settings::QuickReply>();
    if (submission) {
        require(std::isfinite(event.revision) && event.revision>=1 && event.revision<=UINT_MAX &&
                std::floor(event.revision)==event.revision,L"工作台请求标识无效");
        reply->request = static_cast<unsigned>(event.revision);
        if (reply->request<workbenchRequest || reply->request<=workbenchClosedRequest) return;
        workbenchRequest = reply->request;
    }
    if (!workbenchEnabled()) {
        workbenchClosedRequest = std::max(workbenchClosedRequest,workbenchRequest);
        clearWorkbench();
        return;
    }
    workbenchActive = true;
    try {
        require(fullscreen::allowQuickOpen({enabled,server.manual.load(),server.locked.load(),server.fullscreenSuppressed.load()}),L"当前无法操作工作台");
        Object value, response;
        if (submission) {
            require(config.GetNamedBoolean(L"TodoIslandEnabled"),L"待办已关闭");
            for (const auto& previous : workbenchSubmissions) {
                if (previous.reply->request!=reply->request) continue;
                require(previous.command==event.command && previous.input==event.id,L"请求内容已变化，请重新提交");
                server.workbenchReply.store(previous.reply);
                PostMessageW(window,Settings::workbenchReady,0,0);
                return;
            }
            if (event.command==L"workbenchParse") {
                tasks.clearWorkbenchQuick();
                workbenchToken.clear();
                tasks.refresh();
                value.SetNamedValue(L"text",str(event.id));
                tasks.quick(L"quickReminderPreview",value,response,true);
                workbenchToken = field(response,L"previewToken");
                reply->token = workbenchToken;
                reply->message = field(response,L"message")+L" · "+field(response,L"title");
            } else if (event.command==L"workbenchSave") {
                require(!workbenchToken.empty() && event.id==workbenchToken,L"预览已变化，请重新解析");
                tasks.refresh();
                value.SetNamedValue(L"previewToken",str(event.id));
                value.SetNamedValue(L"clientRequestId",str(event.id));
                tasks.quick(L"quickReminderCommit",value,response,true);
                preferred = field(response,L"id");
                nextReminder = 0;
                publish(false);
                SetEvent(server.wake.value);
                reply->saved = true;
                reply->message = L"已创建提醒";
                workbenchToken.clear();
            } else {
                tasks.refresh();
                value.SetNamedValue(L"title",str(clean(event.id,120,true)));
                dispatch(L"todoSave",value,response);
                reply->saved = true;
                reply->message = L"已添加待办";
            }
            workbenchSubmissions.push_back({event.command,event.id,reply});
            if (workbenchSubmissions.size()>32) workbenchSubmissions.pop_front();
        } else if (event.command==L"workbenchAudio") {
            require(workbenchVisible && !testPipe(),L"当前无法调整工作台音量");
            require(std::isfinite(event.revision) && event.revision>=0 && event.revision<=100,L"音量应为0到100");
            const auto row = std::ranges::find(workbenchReadings.rows,event.id,&WorkbenchAudioRow::actionId);
            require(row!=workbenchReadings.rows.end() && !workbenchReadings.endpointId.empty(),L"音频会话已变化，请刷新");
            workbench_audio::Request request;
            request.nowMs = GetTickCount64();
            request.endpointId = workbenchReadings.endpointId;
            request.edits.push_back({event.id,static_cast<int>(std::lround(event.revision))});
            require(workbenchWorker.request(std::move(request)),L"音频服务已停止");
            return;
        } else if (event.command==L"workbenchFocus" || event.command==L"workbenchRest") {
            const bool rest = event.command==L"workbenchRest";
            require(!rest || event.id.empty(),L"休息计时不关联待办");
            const double requested = event.revision==0 ? (rest?5.:25.) : event.revision;
            require(std::isfinite(requested) && requested>=1 && requested<=120 && std::floor(requested)==requested,L"计时分钟数应为1到120");
            const auto seconds = event.id.empty() ? requested*60 : 1500.;
            require(config.GetNamedBoolean(L"TodoIslandEnabled") || event.id.empty(),L"待办已关闭");
            tasks.refresh();
            require(validId(event.id),L"待办标识无效");
            auto index = locate(tasks.todos.items,event.id);
            require(event.id.empty() || index<tasks.todos.items.Size(),L"待办已移除，请刷新");
            if (!event.id.empty()) {
                const auto task = tasks.list().GetObjectAt(index);
                require(!task.GetNamedBoolean(L"completed"),L"待办已完成，请刷新");
                auto title = field(task,L"title");
                std::ranges::replace(title,L'\n',L' ');
                size_t characters = 0;
                for (size_t unit=0; unit<title.size(); ++unit) {
                    if ((title[unit]<0xdc00 || title[unit]>0xdfff) && ++characters>60) { title.resize(unit); break; }
                }
                value.SetNamedValue(L"name",str(title));
                value.SetNamedValue(L"todoId",str(event.id));
            } else value.SetNamedValue(L"name",str(rest?L"休息":L"专注"));
            // 同一待办的未结束专注复用原计时器，连续点击不会另建。
            for (const auto& item : focus.timers.items) {
                const auto timer = item.GetObject();
                if (field(timer,L"todoId")==event.id && field(timer,L"mode")== (rest?L"countdown":L"pomodoro") &&
                    timer.GetNamedNumber(rest?L"duration":L"focus")==seconds && (rest?field(timer,L"name")==L"休息":timer.GetNamedNumber(L"rounds")==1) &&
                    !timer.GetNamedBoolean(L"finished")) {
                    workbenchTimerId = field(timer,L"id");
                    publish(false);
                    SetEvent(server.wake.value);
                    return;
                }
            }
            value.SetNamedValue(L"mode",str(rest?L"countdown":L"pomodoro"));
            value.SetNamedValue(rest?L"duration":L"focus",num(seconds));
            value.SetNamedValue(L"rounds",num(1));
            value.SetNamedValue(L"countUp",flag(false));
            focus.operate(L"timerCreate",value,response);
            workbenchTimerId = field(response,L"id");
        } else if (event.command==L"workbenchTimer") {
            const auto index = locate(focus.timers.items,event.id);
            require(index<focus.timers.items.Size(),L"计时器已移除，请刷新");
            require(std::isfinite(event.revision) && event.revision>0,L"计时版本无效");
            Activity timer;
            focus.present(focus.timers.items.GetObjectAt(index),timer);
            value.SetNamedValue(L"id",str(event.id));
            value.SetNamedValue(L"revision",num(event.revision));
            value.SetNamedValue(L"action",str(timer.primary));
            focus.operate(L"timerAction",value,response);
            workbenchTimerId = event.id;
        } else if (event.command==L"workbenchComplete" || event.command==L"workbenchSnooze") {
            require(config.GetNamedBoolean(L"TodoIslandEnabled"),L"待办已关闭");
            tasks.refresh();
            const auto index = locate(tasks.todos.items,event.id);
            require(validId(event.id) && !event.id.empty() && index<tasks.todos.items.Size(),L"待办已移除，请刷新");
            if (tasks.list().GetObjectAt(index).GetNamedBoolean(L"completed")) return;
            value.SetNamedValue(L"id",str(event.id));
            if (event.command==L"workbenchSnooze") {
                const auto now = GetTickCount64();
                std::erase_if(workbenchSnoozes,[&](const auto& item) { return now-item.second>=750; });
                const auto previous = workbenchSnoozes.find(event.id);
                if (previous!=workbenchSnoozes.end() && now-previous->second<750) return;
                value.SetNamedValue(L"minutes",num(10));
                dispatch(L"todoSnooze",value,response);
                workbenchSnoozes[event.id] = now;
            } else dispatch(L"todoComplete",value,response);
        } else if (event.command==L"workbenchMeeting") {
            const auto cfg = calendarConfigFromJson(config);
            require(cfg.enabled,L"日程已关闭");
            const auto current = calendarSync.snapshot(cfg,unixNowModel());
            const auto meeting = std::ranges::find_if(current.upcomingEvents,[&](const auto& item) {
                return utf8ToWideModel(item.uid)==event.id;
            });
            require(meeting!=current.upcomingEvents.end(),L"日程已变化，请刷新");
            const auto now = GetTickCount64();
            if (workbenchMeetingId==event.id && now-workbenchMeetingAt<750) return;
            if (const auto* message = openValidatedMeetingUrl(meeting->meetingUrl,L"workbenchMeeting")) throw message;
            workbenchMeetingId = event.id;
            workbenchMeetingAt = now;
        } else if (event.command==L"workbenchQuotaRefresh") {
            if (!testPipe()) {
                quotaMonitor.triggerRefresh(config.GetNamedObject(L"AiQuotaMonitor",Object{}),
                                            config.GetNamedArray(L"AiQuotaSources",Array{}), directory, true);
            }
        } else throw L"未知工作台操作";
        if (!submission) { publish(false); SetEvent(server.wake.value); return; }
    } catch (const wchar_t* message) { reply->message = message; publish(false); }
      catch (...) { reply->message = L"工作台操作失败"; publish(false); }
    if (submission) server.workbenchReply.store(reply);
    else server.workbenchActionReply.store(reply);
    PostMessageW(window,Settings::workbenchReady,submission ? 0 : 1,0);
}

void Model::publish(bool animate) {
    cacheTracker.markDirty(ipc_cache::SnapshotDomain::Dynamic);
    if (!allowAlerts()) {
        sounds.poll(false);
        deliveries.clear();
        presenting = 0;
        noticeUntil = 0;
    }
    Activity next, todo;
    auto live = server.live.load();
    const bool keepVisible = config.GetNamedBoolean(L"IslandKeepVisibleEnabled");
    const bool hidePaused = config.GetNamedBoolean(L"HideWhenPaused");
    const auto persistentOptions = config.TryLookup(L"persistent");
    const bool hasPersistentOptions = persistentOptions && persistentOptions.ValueType() == JsonValueType::Object;
    const auto defaultMode = keepVisible ? persistent::Mode::AlwaysOn : persistent::Mode::ActiveOnly;
    const auto configuredMode = hasPersistentOptions ? persistent::parseMode(
        field(persistentOptions.GetObject(), L"mode", persistent::modeToString(defaultMode))) : defaultMode;
    const bool residentEnabled = keepVisible && configuredMode != persistent::Mode::ActiveOnly;
    components.clear();
    if (!live || live->canPresentMusic(hidePaused)) components.push_back(L"music");
    running = false;
    for (auto entry : focus.timers.items) {
        auto timer = entry.GetObject();
        components.push_back(L"timer:"+field(timer,L"id"));
        running |= timer.GetNamedBoolean(L"running");
    }
    if (config.GetNamedBoolean(L"TodoIslandEnabled") && tasks.present(todo,preferred)) components.push_back(L"todos");
    auto quotaCfg = config.GetNamedObject(L"AiQuotaMonitor",Object{});
    auto quotaSources = config.GetNamedArray(L"AiQuotaSources",Array{});
    bool showQuota = quotaCfg.GetNamedBoolean(L"enabled",false) &&
        (quotaCfg.GetNamedBoolean(L"codex",false) || quotaCfg.GetNamedBoolean(L"claude",false) ||
         quotaCfg.GetNamedBoolean(L"antigravity",false) || quotaCfg.GetNamedBoolean(L"cursor",false) ||
         quotaSources.Size() > 0);
    Object cachedQuotaSnap{nullptr};
    std::vector<QuotaRow> filteredQuotaRows;
    std::vector<QuotaRow> workbenchQuotaRows;
    if (showQuota) {
        cachedQuotaSnap = quotaMonitor.snapshot(quotaCfg, quotaSources, testPipe() ? Path{} : directory);
        auto rArr = cachedQuotaSnap.GetNamedArray(L"readings", Array{});
        for (unsigned i = 0; i < rArr.Size(); ++i) {
            auto rObj = rArr.GetObjectAt(i);
            QuotaRow row;
            row.provider = field(rObj, L"provider", L"");
            row.name = field(rObj, L"name", L"AI");
            row.plan = field(rObj, L"plan", L"");
            row.status = field(rObj, L"status", L"");
            if (auto fv = rObj.TryLookup(L"fiveHour"); fv && fv.ValueType() == JsonValueType::Number) {
                row.hourPct = static_cast<float>(std::clamp(fv.GetNumber(), 0.0, 100.0));
            }
            if (auto wv = rObj.TryLookup(L"weekly"); wv && wv.ValueType() == JsonValueType::Number) {
                row.weekPct = static_cast<float>(std::clamp(wv.GetNumber(), 0.0, 100.0));
            }
            auto ms = rObj.GetNamedArray(L"metrics", Array{});
            const int64_t nowUnixSec = unixNowModel();
            auto formatResetText = [&](int64_t resetAt) -> std::wstring {
                if (resetAt <= 0) return {};
                const int64_t diff = resetAt - nowUnixSec;
                if (diff <= 0) return L"即将重置";
                time_t tt = static_cast<time_t>(resetAt);
                struct tm lt{};
                localtime_s(&lt, &tt);
                time_t nowTt = static_cast<time_t>(nowUnixSec);
                struct tm nowLt{};
                localtime_s(&nowLt, &nowTt);
                wchar_t clockBuf[64]{};
                if (lt.tm_year == nowLt.tm_year && lt.tm_yday == nowLt.tm_yday) {
                    std::swprintf(clockBuf, ARRAYSIZE(clockBuf), L"%02d:%02d", lt.tm_hour, lt.tm_min);
                } else {
                    std::swprintf(clockBuf, ARRAYSIZE(clockBuf), L"%02d/%02d %02d:%02d", lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min);
                }
                wchar_t relBuf[32]{};
                if (diff >= 86400) {
                    std::swprintf(relBuf, ARRAYSIZE(relBuf), L"%.1f天", static_cast<double>(diff) / 86400.0);
                } else if (diff >= 3600) {
                    std::swprintf(relBuf, ARRAYSIZE(relBuf), L"%.1f小时", static_cast<double>(diff) / 3600.0);
                } else {
                    std::swprintf(relBuf, ARRAYSIZE(relBuf), L"%lld分", std::max<long long>(1, diff / 60));
                }
                return std::wstring(clockBuf) + L" 重置 · 剩 " + relBuf;
            };
            for (unsigned mi = 0; mi < ms.Size() && row.metrics.size() < 6; ++mi) {
                if (ms.GetAt(mi).ValueType() != JsonValueType::Object) continue;
                auto mObj = ms.GetObjectAt(mi);
                QuotaMetric qm;
                qm.label = field(mObj, L"label", L"");
                qm.value = field(mObj, L"value", L"");
                if (auto rv = mObj.TryLookup(L"remaining"); rv && rv.ValueType() == JsonValueType::Number) {
                    qm.remaining = static_cast<float>(std::clamp(rv.GetNumber(), 0.0, 100.0));
                }
                if (auto rsv = mObj.TryLookup(L"resetAt"); rsv && rsv.ValueType() == JsonValueType::Number) {
                    const double rawReset = rsv.GetNumber();
                    if (std::isfinite(rawReset) && rawReset > 0.0 && rawReset < 9223372036854775808.0) {
                        qm.resetText = formatResetText(static_cast<int64_t>(rawReset));
                    }
                }
                if (!qm.label.empty() || qm.remaining >= 0.f) {
                    row.metrics.push_back(std::move(qm));
                }
            }
            float pct = row.hourPct >= 0.f ? row.hourPct : row.weekPct;
            if (pct < 0.f && ms.Size() > 0) {
                if (auto rv = ms.GetObjectAt(0).TryLookup(L"remaining"); rv && rv.ValueType() == JsonValueType::Number) {
                    pct = static_cast<float>(std::clamp(rv.GetNumber(), 0.0, 100.0));
                }
            }
            const bool hasRealMetric = (pct >= 0.f || ms.Size() > 0);
            if (pct >= 0.f) {
                row.percent = pct;
                wchar_t buf[32]{};
                std::swprintf(buf, ARRAYSIZE(buf), L"%.0f%%", row.percent);
                row.detail = buf;
            } else {
                row.detail = (ms.Size() > 0) ? field(ms.GetObjectAt(0), L"value", row.status) : row.status;
            }
            if (hasRealMetric || testPipe()) {
                workbenchQuotaRows.push_back(row);
            }
            // 生产环境按“用户正在运行什么 Agent 就上什么 Agent”原则过滤：
            // 1) 未运行的本机 Agent 不硬塞上岛；2) 无真实额度读数的空项（如“暂无未过期的额度记录”）不占胶囊。
            if (!testPipe()) {
                if (!hasRealMetric) continue;
                if (isLocalAgentProvider(row.provider)) {
                    const bool isRunning = std::ranges::find(runningAgents, row.provider) != runningAgents.end();
                    if (!isRunning) continue;
                }
            }
            filteredQuotaRows.push_back(std::move(row));
        }
        if (!testPipe() && !workbenchQuotaRows.empty()) {
            std::stable_sort(workbenchQuotaRows.begin(), workbenchQuotaRows.end(), [&](const QuotaRow& a, const QuotaRow& b) {
                const bool aFg = (!foregroundAgent.empty() && a.provider == foregroundAgent);
                const bool bFg = (!foregroundAgent.empty() && b.provider == foregroundAgent);
                if (aFg != bFg) return aFg;
                const bool aRun = std::ranges::find(runningAgents, a.provider) != runningAgents.end();
                const bool bRun = std::ranges::find(runningAgents, b.provider) != runningAgents.end();
                if (aRun != bRun) return aRun;
                const float aPct = a.percent >= 0.f ? a.percent : 101.f;
                const float bPct = b.percent >= 0.f ? b.percent : 101.f;
                return aPct < bPct;
            });
        }
        if (workbenchQuotaRows.size() > 4) workbenchQuotaRows.resize(4);
        if (!testPipe() && !filteredQuotaRows.empty()) {
            // 当前前台激活窗口对应的 Agent 置顶排第 0 位，其余运行中有数据 Agent 按余量由低到高排序
            std::stable_sort(filteredQuotaRows.begin(), filteredQuotaRows.end(), [&](const QuotaRow& a, const QuotaRow& b) {
                const bool aFg = (!foregroundAgent.empty() && a.provider == foregroundAgent);
                const bool bFg = (!foregroundAgent.empty() && b.provider == foregroundAgent);
                if (aFg != bFg) return aFg;
                const float aPct = a.percent >= 0.f ? a.percent : 101.f;
                const float bPct = b.percent >= 0.f ? b.percent : 101.f;
                return aPct < bPct;
            });
        }
        if (filteredQuotaRows.size() > 4) filteredQuotaRows.resize(4);
        if (!testPipe() && filteredQuotaRows.empty()) {
            showQuota = false;
        }
    }
    if (showQuota) components.push_back(L"quota");
    auto calCfg = calendarConfigFromJson(config);
    auto activeCal = calCfg.enabled ? calendarSync.activeCountdown(calCfg, unixNowModel()) : std::nullopt;
    hasActiveCalendar = activeCal.has_value();
    if (activeCal) components.push_back(L"calendar");
    Text waitingApprovalComp;
    if (aiSessions.config().enabled) {
        for (const auto& s : aiSessions.sessions()) {
            const Text compId = L"ai_session:" + Text(winrt::to_hstring(s.id));
            components.push_back(compId);
            if (waitingApprovalComp.empty() && s.status == ai_session::SessionStatus::WaitingApproval) {
                waitingApprovalComp = compId;
            }
        }
    }
    extensions.appendComponents(components);
    Activity shelfCard, clipboardCard, inboxCard;
    auto safeFlag = [&](std::wstring_view k, bool def) {
        auto v = config.TryLookup(k);
        return (v && v.ValueType() == JsonValueType::Boolean) ? v.GetBoolean() : def;
    };
    const bool hasShelfCard = fileShelf.presentCard(shelfCard, safeFlag(L"FileShelfEnabled", true), shelfDragHover);
    const bool hasClipboardCard = clipboardHistory.presentCard(clipboardCard, safeFlag(L"ClipboardHistoryEnabled", false));
    const bool hasInboxCard = notificationInbox.presentCard(inboxCard, safeFlag(L"NotificationInboxEnabled", true));
    if (hasShelfCard) components.push_back(L"shelf:main");
    if (hasClipboardCard) components.push_back(L"clipboard:main");
    if (hasInboxCard) components.push_back(L"inbox:main");
    if (pluginCards.config().enabled) {
        for (const auto& card : pluginCards.lastResult().cards) {
            if (!card.pluginId.empty()) {
                components.push_back(L"plugincard:" + utf8ToWidePlugin(card.pluginId));
            }
        }
    }
    bool showResident = residentEnabled && (config.GetNamedBoolean(L"IslandResidentShowTime") ||
        config.GetNamedBoolean(L"IslandResidentShowSystem") || config.GetNamedBoolean(L"IslandResidentShowDevices"));
    if (showResident) components.push_back(L"resident");
    if (config.Lookup(L"IslandModuleOrder").ValueType()==JsonValueType::Array) {
        auto order = config.GetNamedArray(L"IslandModuleOrder");
        auto rank = [&](View id) {
            if (id.starts_with(L"timer:")) id = L"focus";
            for (unsigned index=0; index<order.Size(); ++index) if (order.GetStringAt(index)==id) return index;
            return order.Size();
        };
        std::stable_sort(components.begin(),components.end(),[&](auto& left,auto& right){return rank(left)<rank(right);});
    }
    if (components.empty()) {
        selected.clear();
    } else if (std::ranges::find(components,selected)==components.end()) {
        selected = components.front();
    }
    // 当任一 AI 会话进入等待审批/等待回复时，自动置顶聚焦到当前灵动岛，方便直接一键批准/拒绝/作答
    if (!practice.active && !waitingApprovalComp.empty()) {
        selected = waitingApprovalComp;
    }
    if (practice.active) {
        components.clear();
        components.push_back(L"practice:first");
        components.push_back(L"practice:second");
        if (selected != L"practice:first" && selected != L"practice:second") selected = L"practice:first";
        next.card = Card::clock;
        next.id = selected;
        next.title = (selected == L"practice:second") ? L"练习卡片 B" : L"练习卡片 A";
        Text curStep = practice.index < practice.steps.size() ? practice.steps[practice.index] : Text(L"done");
        next.value = L"手势实操";
        if (curStep == L"clickExpand") next.detail = L"点击胶囊，展开卡片";
        else if (curStep == L"hoverExpand") next.detail = L"移到胶囊上，展开卡片";
        else if (curStep == L"clickCollapse") next.detail = L"点击卡片空白处，收起";
        else if (curStep == L"hoverCollapse") next.detail = L"移开指针，收起卡片";
        else if (curStep == L"swipe") next.detail = L"滚动鼠标滚轮，切换练习卡片";
        else if (curStep == L"hide") next.detail = L"右键点击，暂时隐藏";
        else if (curStep == L"recover") next.detail = L"点击顶部蓝色边条或托盘恢复";
        else next.detail = L"实操完成，可在控制中心点击完成教程";
        next.keepVisible = true;
        next.hidePaused = false;
        next.dockMode = L"Top";
        next.taskbar.enabled = false;
        next.persistent.mode = persistent::Mode::ActiveOnly;
    } else if (selected==L"todos") next = todo;
    else if (selected==L"calendar" && activeCal) {
        next.card = Card::calendar;
        next.id = L"calendar:" + utf8ToWideModel(activeCal->uid);
        next.title = utf8ToWideModel(activeCal->summary);
        next.value = utf8ToWideModel(calendar::formatCountdownCompact(*activeCal));
        next.calendarRange = utf8ToWideModel(calendar::formatTimeRange(activeCal->startSec, activeCal->endSec, activeCal->allDay));
        next.calendarLocation = utf8ToWideModel(activeCal->location);
        next.calendarOngoing = activeCal->ongoing;
        next.displayLink = utf8ToWideModel(activeCal->meetingUrl);
        next.detail = next.calendarRange;
        if (!next.calendarLocation.empty()) {
            if (!next.detail.empty()) next.detail += L" · ";
            next.detail += next.calendarLocation;
        }
        next.progress = activeCal->progress;
        next.primary = next.displayLink.empty() ? L"calendarRefresh" : L"calendarOpenMeeting";
        next.auxiliary = L"settingsCalendar";
    }
    else if (selected==L"quota") {
        next.card = Card::quota;
        next.id = L"quota";
        next.title = L"AI 额度";
        next.detail = L"监控运行中";
        next.value = L"待刷新";
        next.primary = L"aiQuotaRefresh";
        next.auxiliary = L"settings";
        next.quotaRows = filteredQuotaRows;
        if (!next.quotaRows.empty()) {
            // 始终聚焦排第 0 位的当前前台/活跃 Agent（用户开什么 Agent 胶囊就精准展示哪个）
            next.quotaFocus = 0;
            const auto& firstRow = next.quotaRows.front();
            next.title = firstRow.name;
            next.value = firstRow.detail.empty() ? L"已连接" : firstRow.detail;
            next.progress = firstRow.percent >= 0.f ? (firstRow.percent / 100.f) : 0.f;
        } else {
            next.value = (cachedQuotaSnap && cachedQuotaSnap.GetNamedBoolean(L"pending", false)) ? L"读取中" : L"待检测";
        }
    }
    else if (selected.starts_with(L"timer:")) focus.present(focus.timers.items.GetObjectAt(locate(focus.timers.items,selected.substr(6))),next);
    else if (selected==L"shelf:main" && hasShelfCard) next = shelfCard;
    else if (selected==L"clipboard:main" && hasClipboardCard) next = clipboardCard;
    else if (selected==L"inbox:main" && hasInboxCard) next = inboxCard;
    else if (selected==L"resident") {
        next.card = Card::clock;
        SYSTEMTIME st{};
        GetLocalTime(&st);
        static constexpr const wchar_t* weekdays[]{L"周日",L"周一",L"周二",L"周三",L"周四",L"周五",L"周六"};
        next.residentClock = tasks.now;
        next.residentDate = std::to_wstring(st.wMonth) + L"月" + std::to_wstring(st.wDay) + L"日 " + weekdays[std::min<unsigned>(st.wDayOfWeek, 6)];
        next.residentCpu = metrics.cpuPercent;
        next.residentMem = metrics.memPercent;
        if (!batteries.empty()) {
            next.residentDeviceName = batteries.size() > 1
                ? (batteries.front().name + L" 等 " + std::to_wstring(batteries.size()) + L" 台设备")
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
            next.title = L"系统占用";
            next.value = metrics.cpuPercent >= 0 ? (std::to_wstring(metrics.cpuPercent) + L"%") : (std::to_wstring(metrics.memPercent) + L"%");
            next.detail = (metrics.cpuPercent >= 0 ? (L"CPU " + std::to_wstring(metrics.cpuPercent) + L"% · ") : L"") +
                L"内存 " + std::to_wstring(metrics.memPercent) + L"%";
        } else if (mode == 2 && !batteries.empty()) {
            const auto& bat = batteries.front();
            next.title = bat.name;
            next.value = std::to_wstring(bat.percent) + L"%";
            next.detail = L"无线设备电量";
        } else {
            next.title = L"本地时间";
            next.value = tasks.now;
            next.detail = tasks.today;
        }
    }
    if (!practice.active && presentAiSessionCard(aiSessions, selected, next)) {
        if (selected == extensionFeedbackId && extensionFeedbackUntil) next.extensionFeedback = extensionFeedback;
    } else if (!practice.active && extensions.present(selected,next) && selected == extensionFeedbackId && extensionFeedbackUntil)
        next.extensionFeedback = extensionFeedback;
    if (!practice.active && selected.starts_with(L"plugincard:")) {
        presentPluginCard(pluginCards, selected, next);
    }
    if (!enabled || server.manual || server.fullscreenSuppressed || server.locked || GetTickCount64()>=noticeUntil) { noticeKind.clear(); noticeUntil=0; }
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
    next.suppressedByFullscreen = server.fullscreenSuppressed.load();
    if (!deliveries.empty()) {
        const auto& expected = deliveries.back().card;
        if (expected.card==next.card && expected.id==next.id && expected.title==next.title) next.delivery = presenting;
        else presenting = 0;
    }
    next.topmost = config.GetNamedBoolean(L"AlwaysOnTop");
    next.display = field(config,L"Display");
    {
        auto mmRaw = config.TryLookup(L"MultiMonitor");
        next.multiMonitor = parseMultiMonitorConfigSafe(mmRaw && mmRaw.ValueType() == JsonValueType::Object ? mmRaw.GetObject() : Object{});
    }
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
    next.taskbar.transparent = field(config,L"TaskbarStyle")!=L"Pill";
    next.taskbar.align = field(config,L"TaskbarDockAlign", L"Auto");
    next.taskbar.position = static_cast<float>(std::clamp(config.GetNamedNumber(L"TaskbarPosition"),0.,100.));
    next.taskbar.width = static_cast<float>(std::clamp(config.GetNamedNumber(L"TaskbarWidth"),220.,640.));
    {
        auto tb = config.GetNamedObject(L"taskbar", Object{});
        next.taskbar.autoAvoidIcons = tb.GetNamedBoolean(L"autoAvoidIcons", true);
        if (auto am = field(tb, L"alignMode"); !am.empty()) next.taskbar.align = am;
        if (tb.HasKey(L"positionPct")) next.taskbar.position = static_cast<float>(std::clamp(tb.GetNamedNumber(L"positionPct", 0.), 0., 100.));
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
        next.idleFallback.pauseGraceSeconds = static_cast<int>(std::clamp(idf.GetNamedNumber(L"pauseGraceSeconds", 15.), 0., 300.));
        next.idleFallback.sessionDebounceMs = static_cast<int>(std::clamp(idf.GetNamedNumber(L"sessionDebounceMs", 1800.), 0., 5000.));
        next.idleFallback.aiFailureTolerance = static_cast<int>(std::clamp(idf.GetNamedNumber(L"aiFailureTolerance", 2.), 1., 10.));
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
    next.topFraction = std::clamp(config.GetNamedNumber(L"TopFraction"),0.,1.);
    next.animation = settings_merge::computeIslandAnimationEnabled(
        config.GetNamedBoolean(L"Animation"),
        config.GetNamedBoolean(L"ReduceMotionEnabled"));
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
    next.notificationsEnabled = config.GetNamedBoolean(L"NotificationsEnabled",true);
    next.pauseNotifications = config.GetNamedBoolean(L"PauseNotifications",false);
    next.autoStart = config.GetNamedBoolean(L"AutoStart",false);
    next.hiddenDisplay = field(config,L"HiddenDisplay",L"Strip");
    if (next.hiddenDisplay == L"Mini") next.hiddenDisplay = L"Strip";
    next.capsuleRadius = static_cast<float>(std::clamp(config.GetNamedNumber(L"CapsuleCornerRadius",21.),8.,32.));
    next.compactWidth = static_cast<float>(std::clamp(config.GetNamedNumber(L"CompactWidth"),140.,480.));
    next.maxCompact = static_cast<float>(std::clamp(config.GetNamedNumber(L"AutoCompactMaxWidth"),140.,480.));
    next.autoCompact = config.GetNamedBoolean(L"AutoCompactWidth");
    next.hidePaused = hidePaused;
    next.keepVisible = keepVisible;
    next.mini = false; // 已移除迷你胶囊形态
    next.translation = config.GetNamedBoolean(L"Translation");
    applyLyricEffects(next,config);
    next.fontSize = static_cast<float>(std::clamp(config.GetNamedNumber(L"FontSize"),11.,20.));
    next.fontFamily = field(config,L"IslandFontFamily");
    auto layout = config.GetNamedObject(L"MusicCustomLayout");
    if (layout.GetNamedBoolean(L"enabled")) {
        auto geometry = layoutGeometry(layout,next.fontSize);
        next.panel = geometry;
    }
    next.transport = field(config,L"TransportTheme");
    next.musicLayout = field(config,L"MusicExpandedLayout",L"Console");
    next.musicCardMode = field(config,L"MusicCardMode",L"Split");
    next.classicMaterial = field(config,L"ClassicCapsuleMaterial",L"LiquidGlass");
    next.islandMaterial = field(config,L"IslandMaterial",L"LiquidGlass");
    next.miniMaterial = field(config,L"MiniMaterial",L"LiquidGlass");
    next.popupMaterial = field(config,L"PopupMaterial",L"LiquidGlass");
    next.colorSource = field(config,L"IslandColorSource",L"Content");
    next.acrylicCardFrost = static_cast<float>(std::clamp(config.GetNamedNumber(L"AcrylicCardFrost",40.),0.,100.));
    next.acrylicCardOpacity = static_cast<float>(std::clamp(config.GetNamedNumber(L"AcrylicCardOpacity",60.),0.,100.));
    next.acrylicCapsuleFrost = static_cast<float>(std::clamp(config.GetNamedNumber(L"AcrylicCapsuleFrost",40.),0.,100.));
    next.acrylicCapsuleOpacity = static_cast<float>(std::clamp(config.GetNamedNumber(L"AcrylicCapsuleOpacity",0.),0.,100.));
    next.coverBackground = config.GetNamedBoolean(L"CoverBackground",false);
    next.expandedMonet = config.GetNamedBoolean(L"ExpandedMonetEnabled",true);
    next.lyricColorFromCover = config.GetNamedBoolean(L"LyricColorFromCover",false);
    next.expandedCoverOverlay = config.GetNamedBoolean(L"ExpandedCoverOverlay",false);
    next.musicGlow = config.GetNamedBoolean(L"MusicGlowEnabled",false);
    next.timerGlow = config.GetNamedBoolean(L"TimerGlowEnabled",false);
    next.updateGlow = config.GetNamedBoolean(L"UpdateGlowEnabled",false) && updater.transferring();
    next.updateAvailable = updater.updateAvailable();
    next.musicGlowMode = field(config,L"MusicGlowMode",L"Breath");
    auto parseHex = [](View hex, unsigned fallback) -> unsigned {
        if (hex.size()==7 && hex.front()==L'#') return std::wcstoul(std::wstring(hex.substr(1)).c_str(),nullptr,16)&0xffffff;
        return fallback;
    };
    next.seedColor = parseHex(field(config,L"IslandDynamicSeedColor",L"#A9E6CD"), 0xa9e6cd);
    {
        // 默认采用 Apple Music 风格纯净高光白（0xFFFFFF）；仅当用户显式改色或主动开启封面取色时着色，
        // 同时将历史旧版本自动写入的默认淡青/薄荷绿（0xDDF6FF / 0xA9E6CD）平滑收敛回纯白，避免用户未设置却发绿。
        unsigned rawLyric = parseHex(field(config, L"LyricProgressColor", L"#FFFFFF"), 0xffffff);
        if (rawLyric == 0xddf6ffu || rawLyric == 0xa9e6cdu) rawLyric = 0xffffffu;
        next.lyricColor = (next.lyricColorFromCover && next.colorSource == L"Custom" && next.seedColor != 0xa9e6cdu)
            ? next.seedColor : rawLyric;
    }
    next.expandedTextColor = parseHex(field(config,L"ExpandedTextColor",L"#FFFFFF"), 0xffffff);
    next.expandedComponentColor = parseHex(field(config,L"ExpandedComponentColor",L"#A9E6CD"), 0xa9e6cd);
    next.style = {field(config,L"ProgressBarStyle"),field(config,L"ProgressBarThumb"),config.GetNamedBoolean(L"ProgressBarThumbEnabled"),
        config.GetNamedBoolean(L"ProgressBarThumbSpin"),config.GetNamedBoolean(L"ProgressBarGlow")};
    next.opacity = static_cast<float>(std::clamp(config.GetNamedNumber(L"IslandOpacity"),10.,100.)/100);
    // 常驻模式配置反序列化（默认跟随 IslandKeepVisibleEnabled，绝不擅自常驻）
    {
        auto pcfg = persistent::Config::defaults();
        pcfg.mode = configuredMode;
        if (hasPersistentOptions) {
            auto po = persistentOptions.GetObject();
            pcfg.layoutStyle = persistent::parseLayoutStyle(field(po, L"layout_style", L"inline_strip"));
            pcfg.stripStyle = persistent::parseStripStyle(field(po, L"strip_style", L"stacked"));
            pcfg.edgePeekAnchor = persistent::parseEdgeAnchor(field(po, L"edge_peek_anchor", L"top"));
            pcfg.idleContent = persistent::parseIdleContent(field(po, L"idle_content", L"clock"));
            pcfg.idleClockFormat = persistent::parseClockFormat(field(po, L"idle_clock_format", L"date_hm"));
            pcfg.stripMaxTiles = pe_int_guard::roundDoubleToInt<int>(po.GetNamedNumber(L"strip_max_tiles", 10.0), 1, 64, 10);
            pcfg.stripMaxWidth = pe_int_guard::roundDoubleToInt<int>(po.GetNamedNumber(L"strip_max_width", 960.0), 200, 4096, 960);
            pcfg.stripCompressOnMedia = po.GetNamedBoolean(L"strip_compress_on_media", true);
            pcfg.avoidMaximized = po.GetNamedBoolean(L"avoid_maximized", false);
            pcfg.idleOpacity = pe_int_guard::roundDoubleToInt<int>(po.GetNamedNumber(L"idle_opacity", 55.0), 10, 100, 55);
            pcfg.expandTrigger = persistent::parseExpandTrigger(field(po, L"expand_trigger", L"hover"));
            pcfg.hoverExpandDelayMs = pe_int_guard::roundDoubleToInt<int>(po.GetNamedNumber(L"hover_expand_delay_ms", 300.0), 0, 5000, 300);
            pcfg.collapseDelayMs = pe_int_guard::roundDoubleToInt<int>(po.GetNamedNumber(L"collapse_delay_ms", 450.0), 0, 5000, 450);
            pcfg.wheelPagingEnabled = po.GetNamedBoolean(L"wheel_paging_enabled", true);
            pcfg.globalClickThrough = po.GetNamedBoolean(L"global_click_through", false);
            pcfg.reducedMotion = po.GetNamedBoolean(L"reduced_motion", false);
            if (po.HasKey(L"widgets") && po.Lookup(L"widgets").ValueType() == JsonValueType::Array) {
                auto warr = po.GetNamedArray(L"widgets");
                std::vector<persistent::WidgetEntry> parsed;
                for (uint32_t i = 0; i < warr.Size(); ++i) {
                    if (warr.GetAt(i).ValueType() != JsonValueType::Object) continue;
                    auto wi = warr.GetObjectAt(i);
                    auto wid = field(wi, L"id");
                    if (wid.empty()) continue;
                    parsed.push_back(persistent::WidgetEntry{
                        wid,
                        wi.GetNamedBoolean(L"enabled", false),
                        persistent::parseInteractMode(field(wi, L"interact_mode", L"display_only"))
                    });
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
            const bool detail = w.id == L"todo" || w.id == L"ai_quota";
            w.interactMode = detail ? persistent::InteractMode::Expandable
                                    : (compactPager ? persistent::InteractMode::PageOnly : persistent::InteractMode::DisplayOnly);
        }
        pcfg.clamp();
        next.persistent = std::move(pcfg);
        // 统一同步硬件遥测、麦克风、电池与 AI 额度快照供常驻拼接长条直接读取
        next.residentCpu = metrics.cpuPercent;
        next.residentCpuFreqGhz = metrics.cpuFreqGhz;
        next.residentWeatherTemp = weather.temperature();
        next.residentWeatherCode = weather.code();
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
        next.residentMicInUse = metrics.micInUse;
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
        // 卫星岛与常驻槽严格只展示当前正在运行且有真实读数的 Agent（filteredQuotaRows），
        // 彻底杜绝关闭 Cursor 等已退出 Agent 后仍在卫星岛残留过期百分比！
        const auto& gaugeSource = !next.quotaRows.empty() ? next.quotaRows : filteredQuotaRows;
        for (const auto& q : gaugeSource) {
            float pct = q.hourPct < 0 ? q.weekPct : q.weekPct < 0 ? q.hourPct : std::min(q.hourPct, q.weekPct);
            if (pct < 0.f) pct = q.percent;
            if (pct >= 0.f) {
                addGauge(q.provider, static_cast<int>(std::lround(pct)));
            }
        }
    }
    next.center = static_cast<float>(std::clamp(config.GetNamedNumber(L"CenterX"),0.,1.));
    next.gap = static_cast<float>(settings_merge::bounds::clampRange(config.GetNamedNumber(L"IslandTopGap"), settings_merge::bounds::kIslandTopGap));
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
    next.componentCount = static_cast<int>(components.size());
    // 通知或最后一项活动结束后，空列表没有可以继承展开状态的卡片。
    if (components.empty() && !residentEnabled && next.card == Card::music) server.tier = 0;
    next.componentIndex = 0;
    if (!components.empty()) {
        auto selIt = std::ranges::find(components, selected);
        if (selIt != components.end()) {
            next.componentIndex = static_cast<int>(selIt - components.begin());
        }
    }
    if (noticeKind.empty() && components.size()>1) {
        auto index = std::ranges::find(components,selected)-components.begin();
        next.secondary = components[(index+1)%components.size()];
        if (next.hasSatellite() && next.secondary.starts_with(L"timer:")) {
            Activity timer;
            focus.present(focus.timers.items.GetObjectAt(locate(focus.timers.items,next.secondary.substr(6))),timer);
            next.satelliteLabel = timer.value;
            if (!timer.timerIndefinite) next.satellitePercent = static_cast<int>(std::lround(timer.progress*100));
            next.satellitePaused = !timer.running && timer.primary==L"resume";
        } else if (next.hasSatellite() && next.secondary==L"todos") {
            const unsigned done = std::min(todo.todoTotalCount,todo.todoDoneCount);
            const auto left = todo.todoTotalCount-done;
            next.satelliteLabel = left>99 ? L"99+" : std::to_wstring(left);
            if (todo.todoTotalCount) next.satellitePercent = static_cast<int>(100.*done/todo.todoTotalCount);
        } else if (next.hasSatellite() && next.secondary.starts_with(L"practice:")) {
            next.satelliteLabel = next.secondary==L"practice:first" ? L"A" : L"B";
        } else if (next.hasSatellite() && (next.secondary.starts_with(L"plugin:") || next.secondary.starts_with(L"api:"))) {
            Activity extra;
            if (extensions.present(next.secondary,extra) || presentPluginCard(pluginCards, next.secondary, extra)) {
                next.satelliteLabel = next.secondary.starts_with(L"plugin:") ? L"插件" : L"API";
                if (!extra.title.empty() && extra.title.front()>=0x4e00 && extra.title.front()<=0x9fff)
                    next.satelliteLabel = extra.title.substr(0,1);
                float progress = extra.displayIndeterminate ? -1.f : extra.displayProgress;
                for (const auto& block : extra.blocks) {
                    if (block.kind == L"progress") { progress = block.value; break; }
                }
                if (progress>=0) next.satellitePercent = static_cast<int>(std::lround(std::min(1.f,progress)*100));
            }
        }
    }
    server.osdEnabled = config.GetNamedBoolean(L"SystemStateHintsEnabled") && !config.GetNamedBoolean(L"PauseNotifications");
    server.offset = static_cast<int>(std::clamp(config.GetNamedNumber(L"OffsetMilliseconds"),-60000.,60000.));
    // 工作台摘要附加到最终发布帧，不改变底层活动选择和展开层级。
    if (workbenchEnabled()) {
        workbenchActive = true;
        auto& workbench = next.workbench.emplace();
        workbench.todosEnabled = config.GetNamedBoolean(L"TodoIslandEnabled");
        if (workbenchVisible) {
            workbench.cpuPercent = metrics.cpuPercent;
            workbench.memPercent = metrics.memPercent;
            workbench.cpuHistory = workbenchCpuHistory;
            workbench.memHistory = workbenchMemHistory;
            workbench.audioRows = workbenchReadings.rows;
        }
        SYSTEMTIME local{};
        GetLocalTime(&local);
        static constexpr const wchar_t* weekdays[]{L"周日",L"周一",L"周二",L"周三",L"周四",L"周五",L"周六"};
        workbench.dateLabel = std::format(L"{}月{}日 {}",local.wMonth,local.wDay,weekdays[std::min<unsigned>(local.wDayOfWeek,6)]);
        workbench.dayOfMonth = static_cast<int>(local.wDay);
        const auto month = std::chrono::year(static_cast<int>(local.wYear))/std::chrono::month(local.wMonth);
        workbench.firstWeekday = static_cast<int>((std::chrono::weekday(std::chrono::sys_days(month/std::chrono::day(1))).c_encoding()+6)%7);
        workbench.daysInMonth = static_cast<int>(static_cast<unsigned>(std::chrono::year_month_day_last(month/std::chrono::last).day()));
        workbench.daysInPreviousMonth = static_cast<int>(static_cast<unsigned>(std::chrono::year_month_day_last((month-std::chrono::months(1))/std::chrono::last).day()));
        if (config.GetNamedBoolean(L"TodoIslandEnabled")) workbench.todos = todo.todoRows;
        const auto timers = focus.timers.items;
        auto timerIndex = locate(timers,workbenchTimerId);
        if (timerIndex==timers.Size() && selected.starts_with(L"timer:")) timerIndex = locate(timers,selected.substr(6));
        if (timerIndex==timers.Size()) {
            for (unsigned index=0; index<timers.Size(); ++index) {
                if (timers.GetObjectAt(index).GetNamedBoolean(L"running")) { timerIndex=index; break; }
            }
        }
        if (timerIndex==timers.Size() && timers.Size()>0) timerIndex = 0;
        if (timerIndex<timers.Size()) {
            Activity timer;
            focus.present(timers.GetObjectAt(timerIndex),timer);
            workbench.timerId = timer.id;
            workbench.timerTitle = timer.title;
            workbench.timerValue = timer.value;
            workbench.timerAction = timer.primary;
            workbench.timerRevision = timer.revision;
            workbench.timerRunning = timer.running;
            workbench.timerProgress = timer.progress;
        }
        if (calCfg.enabled) {
            const auto upcoming = calendarSync.snapshot(calCfg,unixNowModel()).upcomingEvents;
            if (!upcoming.empty()) {
                const auto& meeting = upcoming.front();
                workbench.meetingId = utf8ToWideModel(meeting.uid);
                workbench.meetingTitle = utf8ToWideModel(meeting.summary);
                workbench.meetingTime = utf8ToWideModel(calendar::formatTimeRange(meeting.startSec,meeting.endSec,meeting.allDay));
                workbench.canJoin = calendar::validateCalendarUrl(meeting.meetingUrl);
            }
        }
        workbench.quotaEnabled = quotaCfg.GetNamedBoolean(L"enabled", false) || quotaSources.Size() > 0;
        workbench.quotaPending = cachedQuotaSnap && cachedQuotaSnap.GetNamedBoolean(L"pending", false);
        workbench.quotaRows = std::move(workbenchQuotaRows);
    } else clearWorkbench();
    auto previous = server.activity.load();
    if (!previous || *previous!=next || animate) {
        server.activity.store(std::make_shared<Activity>(std::move(next)));
        PostMessageW(window,Settings::changed,animate,0);
        SetEvent(server.wake.value);
    }
}

void Model::snapshot(const Object& state) {
    const auto now = GetTickCount64();
    reconcileAutoStartFromSystem(true, false);
    drainAsyncResults();
    extensions.snapshot(state);
    if (!cachedPluginCards || cacheTracker.needsRebuild(ipc_cache::SnapshotDomain::PluginCards)) {
        cachedPluginCards = pluginCardsSnapshotObject(pluginCards);
        cacheTracker.markBuilt(ipc_cache::SnapshotDomain::PluginCards);
    }
    state.SetNamedValue(L"pluginCards", cachedPluginCards);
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
        cachedOverviewWidgets = nullptr;
        cacheTracker.markDirty(ipc_cache::SnapshotDomain::Settings);
    }
    state.SetNamedValue(L"settings",centerSettings);
    state.SetNamedValue(L"quickHotkey",config.Lookup(L"QuickReminderHotkey"));
    state.SetNamedValue(L"quickHotkeyActive",flag(binding.active()));
    {
        hotkey_engine::HotkeyConfigMap curCfg;
        hotkey_engine::HotkeyRegistrationReport curRep;
        {
            std::scoped_lock lock(server.hotkeyLock);
            curCfg = server.desiredHotkeys;
            curRep = server.hotkeyReport;
        }
        state.SetNamedValue(L"islandHotkeys", hotkeyReportToJson(curCfg, curRep));
    }
    if (testPipe()) state.SetNamedValue(L"mutedCueCount",num(mutedCues));
    state.SetNamedValue(L"displays",monitors);
    state.SetNamedValue(L"islandEnabled",flag(enabled));
    state.SetNamedValue(L"sessionLocked",flag(server.locked));
    Object osd;
    int bits = server.locks.load();
    if (server.osdEnabled && bits>=0) {
        osd.SetNamedValue(L"caps",flag((bits&1)!=0));
        osd.SetNamedValue(L"num",flag((bits&2)!=0));
    } else {
        osd.SetNamedValue(L"caps",nil());
        osd.SetNamedValue(L"num",nil());
    }
    osd.SetNamedValue(L"hooked",flag(false));
    osd.SetNamedValue(L"mic",system.microphone ? flag(*system.microphone) : nil());
    osd.SetNamedValue(L"touch",system.touchpad ? flag(*system.touchpad) : nil());
    osd.SetNamedValue(L"micSupported",flag(system.microphone.has_value()));
    osd.SetNamedValue(L"touchSupported",flag(system.touchpad.has_value()));
    state.SetNamedValue(L"systemState",osd);
    // 锁屏期间跳过桌面指标与音量查询；岛内遥测按真实可见性（含全屏抑制）门控
    telemetry::VisibilityState snapshotVis{};
    snapshotVis.enabled = enabled;
    snapshotVis.manualHidden = server.manual;
    snapshotVis.locked = server.locked;
    snapshotVis.fullscreen = server.fullscreenSuppressed;
    snapshotVis.desktopConsumersActive = desktopGpu || desktopNet || desktopDisk || desktopAudio;
    snapshotVis.production = server.media && !testPipe();
    telemetry::FeatureFlags snapshotFlags{};
    snapshotFlags.desktopGpu = desktopGpu;
    snapshotFlags.desktopNet = desktopNet;
    snapshotFlags.desktopDisk = desktopDisk;
    snapshotFlags.desktopAudio = desktopAudio;
    snapshotFlags.desktopBattery = desktopBattery;
    const auto snapshotProbe = telemetry::evaluateProbes(snapshotVis, snapshotFlags);
    bool wantVolumePoll = false;
    if (desktopAudio && snapshotProbe.sampleSnapshotVolume && now >= nextVolume) {
        wantVolumePoll = true;
        nextVolume = now + 1000;
    }
    if (snapshotProbe.sampleSnapshotMetrics || wantVolumePoll) {
        requestMetricsAsync(now, desktopGpu, desktopNet, desktopDisk, false, wantVolumePoll);
    }
    Object systemMetrics;
    if (metrics.cpuPercent >= 0) systemMetrics.SetNamedValue(L"cpuPercent",num(metrics.cpuPercent));
    if (metrics.memPercent >= 0) systemMetrics.SetNamedValue(L"memoryPercent",num(metrics.memPercent));
    auto metric = [&](View key,double reading) {
        if (reading >= 0) systemMetrics.SetNamedValue(key,num(reading));
    };
    metric(L"gpuPercent",metrics.gpuPercent);
    metric(L"diskPercent",metrics.diskPercent);
    metric(L"readKiB",metrics.diskReadKbps);
    metric(L"writeKiB",metrics.diskWriteKbps);
    metric(L"rxKiB",metrics.netRxKbps);
    metric(L"txKiB",metrics.netTxKbps);
    if (desktopAudio) {
        metric(L"volume",desktopVolume.level);
        systemMetrics.SetNamedValue(L"muted",flag(desktopVolume.muted));
    }
    if (metrics.memTotalGib > 0) {
        systemMetrics.SetNamedValue(L"memoryUsedGiB",num(metrics.memUsedGib));
        systemMetrics.SetNamedValue(L"memoryTotalGiB",num(metrics.memTotalGib));
        systemMetrics.SetNamedValue(L"memoryUsedGib",num(metrics.memUsedGib));
        systemMetrics.SetNamedValue(L"memoryTotalGib",num(metrics.memTotalGib));
    }
    if (metrics.hostBatteryPercent >= 0) {
        systemMetrics.SetNamedValue(L"batteryPercent",num(metrics.hostBatteryPercent));
        systemMetrics.SetNamedValue(L"externalPower",flag(metrics.hostBatteryCharging));
    }
    stats.snapshot(state);
    state.SetNamedValue(L"appRules",automation.list());
    state.SetNamedValue(L"appRuleError",automation.rules.error.empty() ? nil() : str(automation.rules.error));
    state.SetNamedValue(L"foreground",automation.foreground());
    state.SetNamedValue(L"todos",tasks.list());
    state.SetNamedValue(L"today",str(tasks.today));
    state.SetNamedValue(L"now",str(tasks.now));
    if (focusProbeSuffix.empty()) {
        state.SetNamedValue(L"timers", focus.list());
    } else {
        auto baseTimers = focus.list();
        const ipc_cache::FocusTimersCacheKey timersKey{focus.timers.revision, focus.runtimeRevision, focusProbeSuffix};
        if (!focusTimersCacheGuard.tryHit(timersKey) || !cachedFocusTimers) {
            auto timers = Array::Parse(baseTimers.Stringify());
            for (auto item : timers) {
                if (item.ValueType() != JsonValueType::Object) continue;
                auto timer = item.GetObject();
                auto subtitle = field(timer, L"subtitle");
                if (subtitle.find(focusProbeSuffix) == Text::npos) {
                    timer.SetNamedValue(L"subtitle", str(subtitle + L" · " + focusProbeSuffix));
                }
            }
            cachedFocusTimers = timers;
            focusTimersCacheGuard.commit(timersKey);
        }
        state.SetNamedValue(L"timers", cachedFocusTimers);
    }
    state.SetNamedValue(L"templates",focus.templates.items);
    state.SetNamedValue(L"focusResume",nil());
    if (resume) state.SetNamedValue(L"focusResume",resume);
    state.SetNamedValue(L"timerError",focus.timers.error.empty() ? nil() : str(focus.timers.error));
    state.SetNamedValue(L"todoError",tasks.todos.error.empty() ? nil() : str(tasks.todos.error));
    state.SetNamedValue(L"workflowTemplateError",focus.templates.error.empty() ? nil() : str(focus.templates.error));
    state.SetNamedValue(L"fileShelf",fileShelf.snapshot());
    state.SetNamedValue(L"clipboardHistory",clipboardHistory.snapshot());
    state.SetNamedValue(L"notificationInbox",notificationInbox.snapshot());
    state.SetNamedValue(L"lastError",error.empty() ? nil() : str(error));
    state.SetNamedValue(L"recentErrors",recentErrorsJson());
    state.SetNamedValue(L"errorSummary",errorSummaryJson());
    state.SetNamedValue(L"activeComponent",str(components.empty() ? L"" : selected));
    auto activity = server.activity.load();
    Object geometry;
    geometry.SetNamedValue(L"mini",flag(activity->mini));
    geometry.SetNamedValue(L"satellite",flag(activity->hasSatellite()));
    geometry.SetNamedValue(L"horizontalGestures",flag(activity->swipe));
    state.SetNamedValue(L"islandGeometry",geometry);
    auto live = server.live.load();
    if (live && !live->key.empty()) {
        Object media;
        media.SetNamedValue(L"title",str(live->title));
        media.SetNamedValue(L"artist",str(live->artist));
        media.SetNamedValue(L"playing",flag(live->playing));
        media.SetNamedValue(L"position",num(live->position));
        media.SetNamedValue(L"duration",num(live->duration));
        media.SetNamedValue(L"canSeek",flag(live->canSeek));
        const wchar_t* repeatStr = live->repeatMode == RepeatMode::track ? L"track"
                                 : (live->repeatMode == RepeatMode::list ? L"list" : L"none");
        media.SetNamedValue(L"repeatMode",str(repeatStr));
        media.SetNamedValue(L"canChangeRepeat",flag(live->canChangeRepeat));
        media.SetNamedValue(L"shuffleActive",flag(live->shuffleActive));
        media.SetNamedValue(L"canChangeShuffle",flag(live->canChangeShuffle));
        media.SetNamedValue(L"sessionCount",num(static_cast<double>(live->sessionCount)));
        media.SetNamedValue(L"sessionIndex",num(static_cast<double>(live->sessionIndex)));
        state.SetNamedValue(L"media",media);
    }
    if (!testPipe() && !directory.empty()) {
        auto art = live ? live->artwork : nullptr;
        if (art != requestedCoverArt) {
            requestedCoverArt = art;
            Path oldPath = lastCoverPath;
            if (!art) {
                lastCoverArt.reset();
                lastCoverPath.clear();
                if (!oldPath.empty()) {
                    coverWorker.request(CoverWriteRequest{nullptr, {}, std::move(oldPath), 0});
                }
            } else {
                coverWorker.request(CoverWriteRequest{art, directory / L"cache", std::move(oldPath), ++coverSeq});
            }
        }
    }
    if (!lastCoverPath.empty()) {
        Object mp;
        mp.SetNamedValue(L"coverPath", str(lastCoverPath.wstring()));
        state.SetNamedValue(L"musicPreview", mp);
    }
    bool music = activity->card==Card::music;
    float nominal = activity->hasSatellite() ? 288.f : 250.f;
    bool measured = ipc_cache::usesMeasuredCompactWidth(music, static_cast<bool>(live), activity->autoCompact);
    state.SetNamedValue(L"compactTargetWidth",num(measured ? server.compactTarget.load() : nominal));
    state.SetNamedValue(L"compactWidth",num(measured ? server.compactWidth.load() : nominal));
    state.SetNamedValue(L"compactSecondary",str(music && live && !activity->mini ?
        live->secondaryLyric(activity->compactTranslation, activity->chineseTwoLine) : View{}));
    state.SetNamedValue(L"compactHeight",num(activity->mini ? 14 : 42));
    Array list;
    for (auto& component : components) list.Append(str(component));
    state.SetNamedValue(L"components",list);
    state.SetNamedValue(L"pendingPage",pendingPage.empty() ? nil() : str(pendingPage));
    state.SetNamedValue(L"pendingRequestId",num(pendingId));
    if (pendingAction) state.SetNamedValue(L"pendingCenterAction",pendingAction);
    state.SetNamedValue(L"centerFrontend",str(centerFrontendCache.hasValue() && centerFrontendCache.value() ? L"go" : L"missing"));
    state.SetNamedValue(L"bottomOsdVisible",flag(server.bottomVisible));
    state.SetNamedValue(L"dockMode",str(activity->dockMode));
    state.SetNamedValue(L"taskbarMode",flag(activity->taskbar.enabled));
    state.SetNamedValue(L"taskbarTransparent",flag(field(config,L"TaskbarStyle")!=L"Pill"));
    state.SetNamedValue(L"taskbarVisible",flag(server.taskbarVisible));
    state.SetNamedValue(L"taskbarSuppressed",flag(server.taskbarSuppressed));
    state.SetNamedValue(L"taskbarTopDock",flag(server.taskbarTopDock));
    {
        Object idleStatus;
        idleStatus.SetNamedValue(L"aiReady", flag(activity->idleState.aiReady));
        idleStatus.SetNamedValue(L"batteryReady", flag(activity->idleState.batteryReady));
        idleStatus.SetNamedValue(L"systemReady", flag(activity->idleState.systemReady));
        const wchar_t* srcStr = L"None";
        if (activity->idleState.activeSource == idle::Source::AiQuota) srcStr = L"AiQuota";
        else if (activity->idleState.activeSource == idle::Source::WirelessBattery) srcStr = L"WirelessBattery";
        else if (activity->idleState.activeSource == idle::Source::SystemMetrics) srcStr = L"SystemMetrics";
        idleStatus.SetNamedValue(L"activeSource", str(srcStr));
        idleStatus.SetNamedValue(L"title", str(activity->idleState.title));
        idleStatus.SetNamedValue(L"subtitle", str(activity->idleState.subtitle));
        state.SetNamedValue(L"idleFallbackStatus", idleStatus);
    }
    if (!cachedBatteries || cacheTracker.needsRebuild(ipc_cache::SnapshotDomain::Telemetry)) {
        Array batteryList;
        for (const auto& bat : batteries) {
            Object item;
            item.SetNamedValue(L"id",str(bat.id));
            item.SetNamedValue(L"name",str(bat.name));
            item.SetNamedValue(L"percent",num(bat.percent));
            item.SetNamedValue(L"batteryPercent",num(bat.percent));
            item.SetNamedValue(L"connected",flag(true));
            batteryList.Append(item);
        }
        cachedBatteries = batteryList;
        cacheTracker.markBuilt(ipc_cache::SnapshotDomain::Telemetry);
    }
    state.SetNamedValue(L"deviceBatteries",cachedBatteries);
    systemMetrics.SetNamedValue(L"wirelessDevices",cachedBatteries);
    state.SetNamedValue(L"systemMetrics",systemMetrics);
    state.SetNamedValue(L"reminderPlugins",config.GetNamedObject(L"ReminderPlugins",Object{}));
    Object hydrationObj;
    if (hydrationDate != tasks.today) { hydrationDate = tasks.today; hydrationDrankMl = 0; }
    hydrationObj.SetNamedValue(L"drankMl",num(hydrationDrankMl));
    state.SetNamedValue(L"hydrationToday",hydrationObj);
    state.SetNamedValue(L"aiQuota",quotaMonitor.snapshot(
        config.GetNamedObject(L"AiQuotaMonitor",Object{}),
        config.GetNamedArray(L"AiQuotaSources",Array{}),
        testPipe() ? Path{} : directory));
    state.SetNamedValue(L"aiSessions", aiSessionsToJson(aiSessions));
    state.SetNamedValue(L"calendarSync", calendarSnapshotJson(
        calendarSync, config, testPipe() ? Path{} : directory,
        calendarSourcesCache.hasValue() ? &calendarSourcesCache.value() : nullptr));
    auto desktop = config.GetNamedArray(L"DesktopWidgets",Array{});
    auto city = weatherCity();
    if (!cachedOverviewWidgets || cacheTracker.needsRebuild(ipc_cache::SnapshotDomain::Settings)) {
        auto overview = config.GetNamedArray(L"OverviewWidgets",Array{});
        // Older centers look up weather by tile ID even for a global city.
        if (!city.empty()) {
            auto tiles = Array{};
            Object tile{nullptr};
            for (auto entry : overview) {
                if (entry.ValueType() == JsonValueType::Object && field(entry.GetObject(),L"kind") == L"weather") {
                    tile = Object::Parse(entry.Stringify());
                } else tiles.Append(entry);
            }
            if (!tile) {
                tile = Object{};
                tile.SetNamedValue(L"kind", str(L"weather"));
                tile.SetNamedValue(L"id", str(L"overview-weather"));
            }
            auto options = widgetOptions(tile);
            options.SetNamedValue(L"city",str(city));
            tile.SetNamedValue(L"config",options);
            tiles.Append(tile);
            overview = tiles;
        }
        cachedOverviewWidgets = overview;
        cacheTracker.markBuilt(ipc_cache::SnapshotDomain::Settings);
    }
    auto overview = cachedOverviewWidgets;
    state.SetNamedValue(L"desktopWidgets",desktop);
    state.SetNamedValue(L"overviewWidgets",overview);
    state.SetNamedValue(L"widgetPeekPulse",num(static_cast<double>(widgetPeekPulse)));
    {
        auto reading = weather.snapshot();
        if (reading) state.SetNamedValue(L"weather",reading);
        Object data;
        for (const auto& widgets : {overview,desktop}) {
            for (auto entry : widgets) {
                if (entry.ValueType() != JsonValueType::Object) continue;
                auto item = entry.GetObject();
                auto id = field(item,L"id");
                if (id.empty() || (field(item,L"kind") != L"weather" && field(item,L"kind") != L"daylight")) continue;
                auto requested = field(widgetOptions(item),L"city");
                auto sample = reading;
                if (!requested.empty() && requested != city) {
                    auto it = otherCities.find(requested);
                    sample = it == otherCities.end() ? Object{nullptr} : it->second.snapshot();
                }
                if (sample) data.SetNamedValue(id,sample);
            }
        }
        state.SetNamedValue(L"widgetData",data);
    }
    // 下发常驻模式完整配置对象给控制中心（按 activity 快照指针缓存，避免 90ms 重复重建）
    if (!cachedPersistent || cachedPersistentActivity != activity) {
        const auto& pc = activity->persistent;
        Object po;
        persistent::visitConfigSnapshotFields(
            pc,
            [&](const wchar_t* key, const std::wstring& val) { po.SetNamedValue(key, str(val)); },
            [&](const wchar_t* key, int val) { po.SetNamedValue(key, num(val)); },
            [&](const wchar_t* key, bool val) { po.SetNamedValue(key, flag(val)); });
        Array wa;
        for (const auto& w : pc.widgets) {
            Object wi;
            wi.SetNamedValue(L"id", str(w.id));
            wi.SetNamedValue(L"enabled", flag(w.enabled));
            wi.SetNamedValue(L"interact_mode", str(persistent::interactModeToString(w.interactMode)));
            wa.Append(wi);
        }
        po.SetNamedValue(L"widgets", wa);
        cachedPersistent = po;
        cachedPersistentActivity = activity;
    }
    state.SetNamedValue(L"persistent", cachedPersistent);
    state.SetNamedValue(L"version",str(DOTISLE_VERSION_WSTR));
    state.SetNamedValue(L"bundleVersion",str(DOTISLE_VERSION_WSTR));
    state.SetNamedValue(L"processId",num(GetCurrentProcessId()));
    state.SetNamedValue(L"updateChannel",str(field(config,L"UpdateChannel",L"stable")));
    state.SetNamedValue(L"updateSource",str(field(config,L"UpdateSource",L"gitcode")));
    state.SetNamedValue(L"softwareUpdate",updater.snapshot());
    state.SetNamedValue(L"updateGlowActive",flag(activity->updateGlow));
    {
        const bool updateAvail = updater.updateAvailable();
        state.SetNamedValue(L"updateAvailable", flag(updateAvail));
        state.SetNamedValue(L"updateReminderActive", flag(updateAvail));
        state.SetNamedValue(L"updateAvailableVersion", str(updater.availableVersion()));
        state.SetNamedValue(L"updateCheckIntervalMs", num(static_cast<double>(updateScheduler.intervalMs())));
    }
    if (practice.active) {
        state.SetNamedValue(L"gesturePractice",practice.state());
    }
    const auto liveSnap = server.live.load();
    const bool gsmtcOk = liveSnap ? liveSnap->gsmtcAvailable : true;
    const auto activePolicy = server.mediaPolicy.load();
    const bool exclusiveOk = hasExclusiveFallbackAdapters(activePolicy.get(), environment(L"DOTISLE_POC_SOURCE"));
    Object caps;
    caps.SetNamedValue(L"gsmtc", flag(gsmtcOk));
    caps.SetNamedValue(L"localLyrics", flag(true));
    caps.SetNamedValue(L"taskbarMode", flag(true));
    caps.SetNamedValue(L"wirelessBattery", flag(true));
    caps.SetNamedValue(L"appActivation", flag(true));
    caps.SetNamedValue(L"qqTransport", flag(true));
    caps.SetNamedValue(L"onlineLyrics", flag(true));
    caps.SetNamedValue(L"favoriteAction", flag(true));
    caps.SetNamedValue(L"exclusiveAdapters", flag(exclusiveOk));
    state.SetNamedValue(L"capabilities",caps);
    state.SetNamedValue(L"deviceMonitoring",flag(devices.active()));
    state.SetNamedValue(L"deviceVisible",flag(notice.device!=DeviceKind::none && !noticeKind.empty() && server.visible));
    state.SetNamedValue(L"osdVisible",flag(server.bottomVisible || (noticeKind==L"osdPreview" && !server.bottom.load() && server.visible)));
    state.SetNamedValue(L"notificationVisible",flag((noticeKind==L"notificationPreview" || noticeKind==L"notice") && server.visible));
    state.SetNamedValue(L"notificationState",notifications.status());
    state.SetNamedValue(L"notificationHistory",notifications.list());
    state.SetNamedValue(L"imMessages",imSnapshotToJson(imAggregator.snapshot()));
    auto historyError = notifications.history.error.empty() ? notifications.failure : notifications.history.error;
    state.SetNamedValue(L"historyError",historyError.empty() ? nil() : str(historyError));
    state.SetNamedValue(L"capsuleAlertVisible",flag((noticeKind==L"devicePreview" || noticeKind==L"device") && server.visible));
    auto theme = field(config,L"SettingsTheme");
    const bool darkMode = theme==L"Dark" || (theme==L"System" && systemDarkCache.hasValue() && systemDarkCache.value());
    state.SetNamedValue(L"settingsDark",flag(darkMode));
    // 补齐 Go 控制中心读取的顶层状态键（全部源自真实状态，无硬件/无数据时返回规范化空/不可用状态）
    {
        Object bat;
        const bool batAvail = metrics.hostBatteryPercent >= 0;
        bat.SetNamedValue(L"available", flag(batAvail));
        bat.SetNamedValue(L"percent", num(batAvail ? metrics.hostBatteryPercent : -1.0));
        bat.SetNamedValue(L"charging", flag(batAvail && metrics.hostBatteryCharging));
        state.SetNamedValue(L"battery", bat);
    }
    state.SetNamedValue(L"songId", str(live ? live->key : Text{}));
    state.SetNamedValue(L"weatherCity", str(city));
    refreshDesktopWidgetError();
    state.SetNamedValue(L"desktopWidgetError", desktopWidgetError.empty() ? nil() : str(desktopWidgetError));
    state.SetNamedValue(L"desktopWidgetSizes", config.GetNamedObject(L"DesktopWidgetSizes", Object{}));
    state.SetNamedValue(L"moduleReady", flag(moduleReady));
    state.SetNamedValue(L"moduleErrors", moduleErrors.empty() ? nil() : str(moduleErrors));
    state.SetNamedValue(L"moduleManagement", moduleManagementToJson(moduleManager.state()));
    state.SetNamedValue(L"moduleVersions", moduleVersionsToJson(moduleManager.state()));
    {
        HIGHCONTRASTW hc{};
        hc.cbSize = sizeof(hc);
        const bool highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) != FALSE &&
                                  (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
        state.SetNamedValue(L"systemHighContrast", flag(highContrast));
        BOOL clientAnim = TRUE;
        const bool reduceMotion = SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &clientAnim, 0) != FALSE &&
                                  clientAnim == FALSE;
        state.SetNamedValue(L"systemReduceMotion", flag(reduceMotion));
    }
    {
        std::optional<uint32_t> seedRgb;
        if (live && live->artwork) seedRgb = extractArtworkSeedRgb(*live->artwork);
        state.SetNamedValue(L"artworkSeed", seedRgb ? num(static_cast<double>(*seedRgb)) : nil());
    }
    {
        DWORD dwmColor = 0;
        BOOL dwmOpaque = FALSE;
        if (SUCCEEDED(DwmGetColorizationColor(&dwmColor, &dwmOpaque))) {
            state.SetNamedValue(L"systemAccent", num(static_cast<double>(dwmColor & 0xffffffu)));
        } else {
            state.SetNamedValue(L"systemAccent", nil());
        }
    }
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
    fullscreen::RuntimeGateInput gate{};
    gate.enabled = enabled;
    gate.manualHidden = server.manual.load();
    gate.sessionLocked = server.locked.load();
    gate.suppressedByFullscreen = server.fullscreenSuppressed.load();
    require(fullscreen::allowAlerts(gate),L"灵动岛已暂停提示");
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
    struct DispatchCacheGuard {
        Model& self;
        View cmd;
        ~DispatchCacheGuard() {
            self.cacheTracker.markDirty(ipc_cache::SnapshotDomain::Dynamic);
            if (!self.centerSettings) {
                self.cachedOverviewWidgets = nullptr;
                self.systemDarkCache.invalidate();
                self.calendarSourcesCache.invalidate();
                self.cacheTracker.markDirty(ipc_cache::SnapshotDomain::Settings);
            }
            if (cmd.starts_with(L"calendar")) {
                self.calendarSourcesCache.invalidate();
                self.cacheTracker.markDirty(ipc_cache::SnapshotDomain::Calendar);
            } else if (cmd.starts_with(L"pluginCard")) {
                self.cachedPluginCards = nullptr;
                self.cacheTracker.markDirty(ipc_cache::SnapshotDomain::PluginCards);
            }
        }
    } dispatchGuard{*this, command};
    if (command == L"checkUpdate") command = L"updateCheck";
    if (command == L"updateApply") command = L"updateInstall";
    auto value = payload && payload.ValueType()==JsonValueType::Object ? payload.GetObject() : Object{};
    if (command == L"pluginActionInvoke") {
        auto pluginId = field(value,L"pluginId"), surface = field(value,L"surface"), id = field(value,L"actionId");
        auto action = extensions.action(pluginId,surface,id);
        auto args = action.GetNamedValue(L"value");
        if (field(action,L"type") == L"event") extensions.recordAction(pluginId,surface,id,args);
        else dispatch(field(action,L"command"),args,response);
        response.SetNamedValue(L"message",str(L"插件操作已提交"));
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"media") {
        auto current = server.live.load();
        auto action = field(value,L"action");
        if (action == L"cycleSession") {
            require(server.media != nullptr, L"媒体控制器未就绪");
            server.media->cycleSession();
            response.SetNamedValue(L"pending", flag(true));
            return;
        }
        auto control = action==L"toggle" ? Control::play : action==L"previous" ? Control::previous :
            action==L"next" ? Control::next : action==L"seek" ? Control::seek :
            action==L"repeat" ? Control::repeatMode : action==L"shuffle" ? Control::shuffle : Control::none;
        auto seconds = value.GetNamedNumber(L"seconds",control==Control::seek ? -1. : 0.);
        require(current && server.media && control!=Control::none && std::isfinite(seconds) && seconds>=0,L"当前没有可操作的媒体会话或参数无效");
        if (control == Control::seek) {
            require(current->canSeek, L"当前播放器不支持进度拖拽定位（SMTC 未启用 IsPlaybackPositionEnabled）");
        }
        auto id = server.media->enqueue(control,*current,seconds);
        require(id!=0,L"媒体命令被拒绝");
        response.SetNamedValue(L"pending",flag(true));
        response.SetNamedValue(L"commandId",num(static_cast<double>(id)));
        return;
    }
    if (command == L"apiDisplayStatus" || command == L"apiDisplaySet" || command == L"apiDisplayRemove") {
        auto now = GetTickCount64();
        bool refreshed = extensions.refresh(now);
        extensions.display(command, value, response);
        if (command == L"apiDisplaySet" && value.GetNamedBoolean(L"activate",true) && !practice.active) {
            selected = L"api:" + field(value,L"id");
        }
        if (refreshed || command != L"apiDisplayStatus") {
            publish(false);
            SetEvent(server.wake.value);
        }
        response.SetNamedValue(L"selectedComponent",str(selected));
        response.SetNamedValue(L"islandVisible",flag(server.visible.load()));
        return;
    }
    if (command == L"apiDisplayChoice") {
        extensions.chooseDisplay(value, response);
        response.SetNamedValue(L"message", str(L"已记录选项"));
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"pluginCardsRefresh") {
        configurePluginCards();
        pluginCards.refresh(GetTickCount64(), true);
        response.SetNamedValue(L"pluginCards", pluginCardsSnapshotObject(pluginCards));
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"pluginInstall" || command == L"pluginEnable" || command == L"pluginRemove") {
        extensions.change(command, value, response);
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"shelfAdd") {
        auto en = config.TryLookup(L"FileShelfEnabled");
        require(!en || en.ValueType() != JsonValueType::Boolean || en.GetBoolean(), L"文件暂存架已关闭");
        auto id = fileShelf.addPath(field(value, L"path"));
        response.SetNamedValue(L"id", str(id));
        response.SetNamedValue(L"fileShelf", fileShelf.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"shelfRemove") {
        require(fileShelf.remove(field(value, L"id")), L"未找到对应的暂存文件");
        response.SetNamedValue(L"fileShelf", fileShelf.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"shelfClear") {
        fileShelf.clear();
        response.SetNamedValue(L"message", str(L"已清空文件暂存架"));
        response.SetNamedValue(L"fileShelf", fileShelf.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"shelfOpen") {
        fileShelf.openItem(field(value, L"id"));
        response.SetNamedValue(L"message", str(L"已打开文件"));
        return;
    }
    if (command == L"shelfReveal") {
        fileShelf.revealItem(field(value, L"id"));
        response.SetNamedValue(L"message", str(L"已在资源管理器中定位"));
        return;
    }
    if (command == L"shelfDragOut") {
        auto paths = fileShelf.collectDraggablePaths(field(value, L"id"));
        require(!paths.empty(), L"没有可拖出的有效本地文件");
        server.pendingShelfDrag.store(std::make_shared<std::vector<std::wstring>>(std::move(paths)));
        PostMessageW(window, Settings::shelfDragStart, 0, 0);
        response.SetNamedValue(L"message", str(L"已发起拖出"));
        return;
    }
    if (command == L"shelfCopyToClipboard") {
        const unsigned copied = fileShelf.copyToClipboard(field(value, L"id"), window);
        require(copied > 0, L"没有可复制到剪贴板的有效本地文件");
        response.SetNamedValue(L"copiedCount", num(static_cast<double>(copied)));
        response.SetNamedValue(L"message", str(L"已将暂存文件写入系统剪贴板（CF_HDROP）"));
        response.SetNamedValue(L"fileShelf", fileShelf.snapshot());
        return;
    }
    if (command == L"shelfPruneMissing") {
        const unsigned removed = fileShelf.pruneMissing();
        response.SetNamedValue(L"removedCount", num(static_cast<double>(removed)));
        response.SetNamedValue(L"message", str(removed > 0 ? L"已清理失效暂存条目" : L"未发现失效暂存条目"));
        response.SetNamedValue(L"fileShelf", fileShelf.snapshot());
        if (removed > 0) {
            publish(false);
            SetEvent(server.wake.value);
        }
        return;
    }
    if (command == L"shelfPruneExpired") {
        const unsigned removed = fileShelf.pruneExpired();
        response.SetNamedValue(L"removedCount", num(static_cast<double>(removed)));
        response.SetNamedValue(L"message", str(removed > 0 ? L"已清理过期暂存条目" : L"未发现过期暂存条目"));
        response.SetNamedValue(L"fileShelf", fileShelf.snapshot());
        if (removed > 0) {
            publish(false);
            SetEvent(server.wake.value);
        }
        return;
    }
    if (command == L"shelfPin") {
        bool ok = false;
        if (auto pv = value.TryLookup(L"pinned"); pv) {
            require(pv.ValueType() == JsonValueType::Boolean, L"pinned 参数类型无效");
            ok = fileShelf.setPinned(field(value, L"id"), pv.GetBoolean());
        } else {
            ok = fileShelf.togglePin(field(value, L"id"));
        }
        require(ok, L"未找到对应的暂存文件");
        response.SetNamedValue(L"fileShelf", fileShelf.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"clipboardCapture") {
        auto en = config.TryLookup(L"ClipboardHistoryEnabled");
        require(en && en.ValueType() == JsonValueType::Boolean && en.GetBoolean(), L"剪贴板历史已关闭");
        bool isSens = false;
        if (auto sv = value.TryLookup(L"sensitive"); sv) {
            require(sv.ValueType() == JsonValueType::Boolean, L"sensitive 参数类型无效");
            isSens = sv.GetBoolean();
        }
        const Text sourceApp = field(value, L"sourceApp");
        ClipboardCaptureResult res{};
        if (auto fv = value.TryLookup(L"files"); fv && fv.ValueType() == JsonValueType::Array) {
            std::vector<Text> paths;
            for (const auto& item : fv.GetArray()) {
                if (item.ValueType() == JsonValueType::String) paths.push_back(Text(item.GetString()));
            }
            res = clipboardHistory.recordFiles(paths, sourceApp, isSens);
        } else if (value.HasKey(L"text")) {
            res = clipboardHistory.recordText(field(value, L"text"), isSens, sourceApp);
        } else {
            res = clipboardHistory.captureFromSystemClipboard(window);
        }
        response.SetNamedValue(L"captured", flag(res.captured));
        response.SetNamedValue(L"excludedForPrivacy", flag(res.excludedForPrivacy));
        response.SetNamedValue(L"duplicate", flag(res.duplicate));
        if (!res.id.empty()) response.SetNamedValue(L"id", str(res.id));
        if (!res.kind.empty()) response.SetNamedValue(L"kind", str(res.kind));
        if (!res.reason.empty()) response.SetNamedValue(L"message", str(res.reason));
        response.SetNamedValue(L"clipboardHistory", clipboardHistory.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"clipboardSearch") {
        const Text query = value.HasKey(L"query") ? field(value, L"query") : field(value, L"keyword");
        const Text kind = field(value, L"kind");
        bool pinnedOnly = false;
        if (auto pv = value.TryLookup(L"pinnedOnly"); pv) {
            require(pv.ValueType() == JsonValueType::Boolean, L"pinnedOnly 参数类型无效");
            pinnedOnly = pv.GetBoolean();
        }
        unsigned limit = 50;
        if (auto lv = value.TryLookup(L"limit"); lv && lv.ValueType() == JsonValueType::Number && std::isfinite(lv.GetNumber())) {
            limit = static_cast<unsigned>(std::clamp(std::lround(lv.GetNumber()), 1L, static_cast<long>(ClipboardHistory::kMaxItems)));
        }
        unsigned offset = 0;
        if (auto ov = value.TryLookup(L"offset"); ov && ov.ValueType() == JsonValueType::Number && std::isfinite(ov.GetNumber())) {
            offset = static_cast<unsigned>(std::max(0L, std::lround(ov.GetNumber())));
        }
        auto result = clipboardHistory.search(query, kind, pinnedOnly, limit, offset);
        response.SetNamedValue(L"search", result);
        response.SetNamedValue(L"items", result.Lookup(L"items"));
        response.SetNamedValue(L"totalMatched", result.Lookup(L"totalMatched"));
        return;
    }
    if (command == L"clipboardCopy") {
        require(clipboardHistory.copyBackToSystemClipboard(field(value, L"id"), window), L"剪贴板回写失败");
        response.SetNamedValue(L"message", str(L"已回写到系统剪贴板"));
        return;
    }
    if (command == L"clipboardPaste") {
        HWND target = reinterpret_cast<HWND>(server.lastExternalForegroundHwnd.load(std::memory_order_relaxed));
        if (auto hv = value.TryLookup(L"targetHwnd"); hv && hv.ValueType() == JsonValueType::Number && std::isfinite(hv.GetNumber()) && hv.GetNumber() > 0) {
            target = reinterpret_cast<HWND>(static_cast<uintptr_t>(hv.GetNumber()));
        }
        const auto res = clipboardHistory.restoreFocusAndPaste(field(value, L"id"), target, window);
        const bool ok = res.pasted && res.errorCode.empty();
        response.SetNamedValue(L"success", flag(ok));
        response.SetNamedValue(L"copied", flag(res.copied));
        response.SetNamedValue(L"pasted", flag(res.pasted));
        if (!res.errorCode.empty()) response.SetNamedValue(L"errorCode", str(res.errorCode));
        response.SetNamedValue(L"message", str(res.message.empty() && !ok ? L"剪贴板回贴失败" : res.message));
        return;
    }
    if (command == L"clipboardDragOut") {
        auto paths = clipboardHistory.collectDraggablePaths(field(value, L"id"));
        require(!paths.empty(), L"该剪贴板条目不支持直接文件拖出或缓存文件不存在");
        server.pendingClipboardDrag.store(std::make_shared<std::vector<std::wstring>>(std::move(paths)));
        PostMessageW(window, Settings::clipboardDragStart, 0, 0);
        response.SetNamedValue(L"message", str(L"已发起剪贴板条目拖出"));
        return;
    }
    if (command == L"clipboardPin") {
        bool ok = false;
        if (auto pv = value.TryLookup(L"pinned"); pv) {
            require(pv.ValueType() == JsonValueType::Boolean, L"pinned 参数类型无效");
            ok = clipboardHistory.setPinned(field(value, L"id"), pv.GetBoolean());
        } else {
            ok = clipboardHistory.togglePin(field(value, L"id"));
        }
        require(ok, L"未找到对应的剪贴板记录");
        response.SetNamedValue(L"clipboardHistory", clipboardHistory.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"clipboardRemove") {
        require(clipboardHistory.remove(field(value, L"id")), L"未找到对应的剪贴板记录");
        response.SetNamedValue(L"clipboardHistory", clipboardHistory.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"clipboardClear") {
        bool incPinned = false;
        if (auto iv = value.TryLookup(L"includePinned"); iv) {
            require(iv.ValueType() == JsonValueType::Boolean, L"includePinned 参数类型无效");
            incPinned = iv.GetBoolean();
        }
        clipboardHistory.clear(incPinned);
        response.SetNamedValue(L"message", str(incPinned ? L"已清空全部剪贴板历史" : L"已清空非置顶剪贴板历史"));
        response.SetNamedValue(L"clipboardHistory", clipboardHistory.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"inboxMarkRead") {
        bool readVal = true;
        if (auto rv = value.TryLookup(L"read"); rv) {
            require(rv.ValueType() == JsonValueType::Boolean, L"read 参数类型无效");
            readVal = rv.GetBoolean();
        }
        require(notificationInbox.markRead(field(value, L"id"), readVal), L"未找到对应的通知条目");
        response.SetNamedValue(L"notificationInbox", notificationInbox.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"inboxMarkAllRead") {
        notificationInbox.markAllRead();
        response.SetNamedValue(L"message", str(L"通知收件箱已全部标记已读"));
        response.SetNamedValue(L"notificationInbox", notificationInbox.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"inboxRemove") {
        const auto id = field(value, L"id");
        const uint32_t sysId = notificationInbox.findSystemNotificationId(id);
        require(notificationInbox.remove(id), L"未找到对应的通知条目");
        if (sysId != 0 && !testPipe()) {
            notifications.dismissSystemNotification(sysId);
        }
        response.SetNamedValue(L"notificationInbox", notificationInbox.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"inboxClear") {
        const auto sysIds = notificationInbox.collectSystemNotificationIds();
        notificationInbox.clear();
        if (!testPipe()) {
            for (uint32_t sysId : sysIds) {
                notifications.dismissSystemNotification(sysId);
            }
        }
        response.SetNamedValue(L"message", str(L"已清空通知收件箱"));
        response.SetNamedValue(L"notificationInbox", notificationInbox.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"inboxAction") {
        const auto id = field(value, L"id");
        const auto action = field(value, L"action");
        Text msg;
        if (action == L"openSettings") {
            launch_security::LaunchTargetPolicy settingsPolicy{};
            settingsPolicy.allowHttps = false;
            settingsPolicy.allowLocalPath = false;
            settingsPolicy.allowControlledMsSettings = true;
            constexpr std::wstring_view kNotificationSettingsUri = L"ms-settings:notifications";
            const auto checked = launch_security::ValidateLaunchTarget(kNotificationSettingsUri, settingsPolicy);
            require(checked.ok, L"系统通知设置目标未通过安全校验");
            if (!testPipe()) {
                ShellExecuteW(window, L"open", L"ms-settings:notifications", nullptr, nullptr, SW_SHOWNORMAL);
            }
            msg = L"已打开 Windows 系统通知设置";
        } else if (action == L"muteApp") {
            const auto itemOpt = notificationInbox.findItem(id);
            require(itemOpt.has_value(), L"未找到对应的通知条目");
            const Text targetApp = !itemOpt->appId.empty() ? itemOpt->appId : itemOpt->appName;
            require(!targetApp.empty(), L"该通知缺少可静音的来源应用标识");
            require(!invalidSettings, L"当前配置文件异常，无法写入应用静音规则");
            auto next = Object::Parse(config.Stringify());
            std::vector<std::wstring> blocked;
            if (auto bv = next.TryLookup(L"NotificationBlockedApps"); bv && bv.ValueType() == JsonValueType::Array) {
                for (const auto& entry : bv.GetArray()) {
                    if (entry.ValueType() == JsonValueType::String) {
                        blocked.push_back(std::wstring(entry.GetString()));
                    }
                }
            }
            bool blacklistEnabled = next.GetNamedBoolean(L"NotificationBlacklistEnabled", false);
            const auto muteRes = notification_lifecycle::applyAppMuteToBlocklist(
                blocked, blacklistEnabled, itemOpt->appId, itemOpt->appName);
            require(muteRes.applied, L"该应用标识无效，无法加入静音列表");
            Array nextBlocked;
            for (const auto& entry : blocked) nextBlocked.Append(str(entry));
            next.SetNamedValue(L"NotificationBlockedApps", nextBlocked);
            next.SetNamedValue(L"NotificationBlacklistEnabled", flag(blacklistEnabled));
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
            const uint32_t sysId = itemOpt->systemNotificationId;
            notificationInbox.remove(id);
            if (sysId != 0 && !testPipe()) {
                notifications.dismissSystemNotification(sysId);
            }
            msg = muteRes.alreadyMuted ? L"该应用已在通知静音名单中" : L"已静音该应用通知";
        } else {
            msg = notificationInbox.invokeAction(id, action, window, !testPipe());
        }
        response.SetNamedValue(L"message", str(msg));
        response.SetNamedValue(L"notificationInbox", notificationInbox.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"inboxRefresh") {
        notifications.refreshAccessNow();
        if (!testPipe() && config.GetNamedBoolean(L"NotificationsEnabled", true)) {
            notifications.poll(config, GetTickCount64());
        }
        notificationInbox.syncFromNotifications(notifications);
        response.SetNamedValue(L"message", str(L"已刷新通知收件箱"));
        response.SetNamedValue(L"notificationState", notifications.status());
        response.SetNamedValue(L"notificationInbox", notificationInbox.snapshot());
        publish(false);
        SetEvent(server.wake.value);
        return;
    }
    if (command == L"overviewWidgetSet" && field(value,L"kind") == L"weather") {
        auto city = clean(field(value.GetNamedObject(L"config"),L"city"),100);
        require(!city.empty(),L"请输入城市名称");
        value = Object{};
        value.SetNamedValue(L"key",str(L"WeatherCity"));
        value.SetNamedValue(L"value",str(city));
        command = L"update";
    }
    if (command==L"soundPreview" || command==L"deviceSoundPreview") {
        require(allowAlerts(),L"灵动岛已暂停提示");
        Text category = command==L"deviceSoundPreview" ? Text(L"Device") : (value.GetNamedBoolean(L"todo",false) ? Text(L"Todo") : Text(L"Notification"));
        if (auto requestedCat = field(value, L"category"); !requestedCat.empty()) {
            if (requestedCat==L"Notification" || requestedCat==L"Todo" || requestedCat==L"Device" || requestedCat==L"Timer") {
                category = requestedCat;
            }
        }
        sounds.play(config,category,testPipe(),value);
        if (testPipe()) response.SetNamedValue(L"mutedForTest",flag(true));
        return;
    }
    if (command==L"islandPreview" || command==L"playbackProgressPreview") {
        bool bar = command==L"playbackProgressPreview";
        const bool stage = command == L"islandPreview" && value.GetNamedBoolean(L"motionStage", false);
        require((bar || stage || server.visible) &&
            fullscreen::allowLiveUpdates({enabled, server.manual.load(), server.locked.load(), server.fullscreenSuppressed.load()}),
            L"当前没有可预览的内容");
        auto request = std::make_shared<Settings::Preview>();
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
        request->gap = static_cast<float>(settings_merge::bounds::clampRange(value.GetNamedNumber(L"gap",0), settings_merge::bounds::kIslandTopGap));
        request->mode = integer(value,L"mode",0,0,2);
        auto radius = value.GetNamedNumber(L"radius",server.activity.load()->radius);
        if (request->mode==2) request->radius = static_cast<float>(std::clamp(radius,8.,48.));
        if (stage) {
            require(request->mode != 1, L"动效预演仅支持胶囊和展开卡");
            request->motionStage = true;
            request->follow = value.GetNamedBoolean(L"follow", false);
            request->seconds = static_cast<float>(std::clamp(value.GetNamedNumber(L"seconds", 0), 0., 7.999));
            auto sample = std::make_shared<Activity>(*server.activity.load());
            sample->card = Card::music;
            sample->mini = false;
            sample->updateGlow = false;
            sample->secondary.clear();
            const auto material = field(value,L"material");
            require(material == L"LiquidGlass" || material == L"MonetFrost" || material == L"MonetGlass" || material == L"MonetBlur" || material == L"SolidDark" || material == L"ColorCard" ||
                    material == L"Luminous" || material == L"LuminousGlass" || material == L"Mica" || material == L"MicaAlt", L"预演材质无效");
            sample->classicMaterial = sample->islandMaterial = material;
            applyLyricEffects(*sample, value);
            sample->lyricColorFromCover = value.GetNamedBoolean(L"LyricColorFromCover",false);
            sample->musicGlow = value.GetNamedBoolean(L"MusicGlowEnabled",false);
            if (value.GetNamedBoolean(L"plain", false)) sample->animation = false;
            request->layout = std::move(sample);
        }
        if (request->mode==1) {
            auto current = server.activity.load();
            require(!request->mini && !current->secondary.empty() && value.GetNamedBoolean(L"dual",current->satelliteEnabled),L"当前没有同时活动的卫星岛");
        }
        auto future = request->image.get_future();
        server.preview.store(request);
        require(PostMessageW(window,Settings::previewMessage,0,0) && future.wait_for(std::chrono::seconds(2))==std::future_status::ready,L"预览超时");
        auto png = future.get();
        require(!png.empty(),L"预览不可用");
        if (stage) {
            response.SetNamedValue(L"width",num(request->width));
            response.SetNamedValue(L"height",num(request->height));
            response.SetNamedValue(L"padding",num(layoutPadding));
            response.SetNamedValue(L"radius",num(request->radius));
            response.SetNamedValue(L"png",str(png));
            return;
        }
        response.SetNamedValue(L"width",num(bar ? request->progress->width : previewWidth));
        response.SetNamedValue(L"height",num(bar ? 28 : canvasHeight));
        response.SetNamedValue(L"padding",num(0));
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
        if (command==L"todoSave" && !value.HasKey(L"color")) value.SetNamedValue(L"color",config.Lookup(L"TodoDefaultColor"));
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
        if (command==L"workflowTemplateDelete" && payload.ValueType()==JsonValueType::String) value.SetNamedValue(L"id",str(payload.GetString()));
        focus.changeTemplate(command,value,response);
    } else if (command==L"toggleVisibility") {
        enabled = !enabled;
        if (practice.active) advancePractice(enabled ? L"recover" : L"hide");
    }
    else if (command==L"expand") { enabled = true; server.tier = 2; }
    else if (command==L"collapse") { server.tier = 0; }
    else if (command==L"practiceClickExpand") advancePractice(L"clickExpand");
    else if (command==L"practiceHoverExpand") advancePractice(L"hoverExpand");
    else if (command==L"practiceClickCollapse") advancePractice(L"clickCollapse");
    else if (command==L"practiceHoverCollapse") advancePractice(L"hoverCollapse");
    else if (command==L"gesturePractice") {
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
                saveSettings(next);
                config = next;
                centerSettings = nullptr;
            }
            if (owns) stopPractice();
        } else if (act == L"cancel") {
            if (owns) stopPractice();
        } else {
            require(false, L"教程操作无效");
        }
    }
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
            if (practice.active) advancePractice(L"swipe");
        }
        enabled = true;
    } else if (command==L"update" || command==L"resetMotion" || command==L"resetAppearance" || command==L"resetSettingsColors" || command==L"toggleNotifications" || command==L"toggleAutoStart" ||
        command==L"soundSelect" || command==L"resetBuiltinSounds") {
        const bool repaint = configure(command,value);
        refreshWidgetSources();
        if (!repaint) {
            SetEvent(server.wake.value);
            return;
        }
    }
    else if (command==L"settings") showCenter(value);
    else if (command==L"settingsFocus") showCenter(Object::Parse(LR"({"page":"focus"})"));
    else if (command==L"settingsCalendar") showCenter(Object::Parse(LR"({"page":"calendar"})"));
    else if (command==L"calendarOpenMeeting") {
        std::string urlUtf8 = wideToUtf8Model(clean(field(value, L"url"), 2048));
        if (urlUtf8.empty()) {
            auto calCfg = calendarConfigFromJson(config);
            auto activeCal = calCfg.enabled ? calendarSync.activeCountdown(calCfg, unixNowModel()) : std::nullopt;
            if (activeCal) urlUtf8 = activeCal->meetingUrl;
        }
        if (const auto* errorMessage = openValidatedMeetingUrl(urlUtf8, L"calendarOpenMeeting")) {
            throw errorMessage;
        }
        response.SetNamedValue(L"message", str(L"已打开会议链接"));
    }
    else if (command==L"pageSeen") {
        if (value.GetNamedNumber(L"requestId",pendingId)==pendingId) { pendingPage.clear(); pendingAction = nullptr; }
    } else if (command==L"pendingActionSeen") {
        pendingAction = nullptr;
    } else if (command==L"clearError") {
        error.clear();
    } else if (command==L"dismissNotice") {
        if (noticeKind == L"notice" && notice.systemNotificationId != 0 && !testPipe()) {
            notifications.dismissSystemNotification(notice.systemNotificationId);
        }
        notice.systemNotificationId = 0;
        noticeUntil = 0;
        noticeKind.clear();
    } else if (command==L"synchronize") {
        refreshDisplays();
        requestMetricsAsync(GetTickCount64(),desktopGpu,desktopNet,desktopDisk,false,false,true);
        response.SetNamedValue(L"synchronized",flag(true));
    } else if (command==L"reloadSettings") {
        Text reloadErr;
        if (!reloadSettings(&reloadErr)) {
            response.SetNamedValue(L"success", flag(false));
            response.SetNamedValue(L"errorCode", str(L"RELOAD_FAILED"));
            response.SetNamedValue(L"message", str(reloadErr.empty() ? L"重新加载配置失败，原文件已保留" : reloadErr));
            return;
        }
        response.SetNamedValue(L"reloaded", flag(true));
        response.SetNamedValue(L"stateGeneration", num(stateGeneration));
        return;
    } else if (command==L"exportConfigBackup") {
        // 导出前先落盘当前内存中的计时器/统计/规则增量，确保导出的备份包包含最新状态
        flush();
        std::filesystem::path dest;
        auto destStr = field(value, L"path");
        if (!destStr.empty()) dest = Path(destStr);
        std::optional<bool> includeClipboard;
        if (auto ic = value.TryLookup(L"includeClipboard"); ic && ic.ValueType()==JsonValueType::Boolean) {
            includeClipboard = ic.GetBoolean();
        }
        std::optional<bool> includeClipboardImages;
        if (auto ici = value.TryLookup(L"includeClipboardImages"); ici && ici.ValueType()==JsonValueType::Boolean) {
            includeClipboardImages = ici.GetBoolean();
        }
        const backup::ExportOptions opts = backup::resolveExportOptions(includeClipboard, includeClipboardImages);
        backup::JsonValue currentJson;
        const std::string configUtf8 = winrt::to_string(config.Stringify());
        const backup::JsonValue* overridePtr = nullptr;
        if (!invalidSettings && backup::parseJsonStrict(configUtf8, currentJson, nullptr) && currentJson.isObject()) {
            overridePtr = &currentJson;
        }
        auto exp = backup::exportConfigBackupWithOptions(directory, dest, overridePtr, opts);
        if (!exp.success) {
            response.SetNamedValue(L"success", flag(false));
            response.SetNamedValue(L"errorCode", str(winrt::to_hstring(exp.error.code)));
            response.SetNamedValue(L"message", str(winrt::to_hstring(exp.error.messageZh)));
            return;
        }
        response.SetNamedValue(L"schemaVersion", num(exp.bundle.schemaVersion));
        response.SetNamedValue(L"appVersion", str(winrt::to_hstring(exp.bundle.appVersion)));
        response.SetNamedValue(L"exportedAt", str(winrt::to_hstring(exp.bundle.exportedAt)));
        response.SetNamedValue(L"checksum", str(winrt::to_hstring(exp.bundle.checksum)));
        response.SetNamedValue(L"strippedCount", num(static_cast<double>(exp.strippedSensitiveCount)));
        response.SetNamedValue(L"clipboardEntryCount", num(static_cast<double>(exp.clipboardEntryCount)));
        response.SetNamedValue(L"clipboardImageCount", num(static_cast<double>(exp.clipboardImageCount)));
        response.SetNamedValue(L"skippedImageCount", num(static_cast<double>(exp.skippedImageCount)));
        Array catArr;
        for (const auto& cat : exp.strippedCategories) {
            Object co;
            co.SetNamedValue(L"category", str(winrt::to_hstring(cat.category)));
            co.SetNamedValue(L"labelZh", str(winrt::to_hstring(cat.labelZh)));
            co.SetNamedValue(L"count", num(static_cast<double>(cat.count)));
            catArr.Append(co);
        }
        response.SetNamedValue(L"strippedCategories", catArr);
        Array hintArr;
        for (const auto& h : exp.reenterCredentials) {
            Object ho;
            ho.SetNamedValue(L"id", str(winrt::to_hstring(h.id)));
            ho.SetNamedValue(L"titleZh", str(winrt::to_hstring(h.titleZh)));
            ho.SetNamedValue(L"locationZh", str(winrt::to_hstring(h.locationZh)));
            ho.SetNamedValue(L"reasonZh", str(winrt::to_hstring(h.reasonZh)));
            hintArr.Append(ho);
        }
        response.SetNamedValue(L"reenterCredentials", hintArr);
        if (!exp.outputPath.empty()) {
            response.SetNamedValue(L"path", str(exp.outputPath.wstring()));
        } else {
            Object parsedBackup{nullptr};
            if (Object::TryParse(winrt::to_hstring(exp.json), parsedBackup)) {
                response.SetNamedValue(L"backup", parsedBackup);
            }
        }
        return;
    } else if (command==L"importConfigBackup") {
        require(!directory.empty(), L"未启用持久化数据目录");
        flush();
        backup::ImportResult imp;
        auto srcPath = field(value, L"path");
        auto rawJson = field(value, L"json");
        if (!srcPath.empty()) {
            imp = backup::importConfigBackupFile(directory, Path(srcPath));
        } else if (!rawJson.empty()) {
            imp = backup::importConfigBackupBytes(directory, winrt::to_string(rawJson));
        } else if (auto bk = value.TryLookup(L"backup"); bk && bk.ValueType()==JsonValueType::Object) {
            imp = backup::importConfigBackupBytes(directory, winrt::to_string(bk.Stringify()));
        } else {
            imp.error = {"MISSING_INPUT", "缺少备份文件路径或 JSON 内容", "Missing backup path or JSON payload"};
        }
        if (!imp.success) {
            response.SetNamedValue(L"success", flag(false));
            response.SetNamedValue(L"errorCode", str(winrt::to_hstring(imp.error.code)));
            response.SetNamedValue(L"message", str(winrt::to_hstring(imp.error.messageZh)));
            response.SetNamedValue(L"transactionRolledBack", flag(imp.transactionRolledBack));
            return;
        }
        Text reloadErr;
        if (!reloadSettings(&reloadErr, true)) {
            response.SetNamedValue(L"success", flag(false));
            response.SetNamedValue(L"errorCode", str(L"RELOAD_FAILED"));
            response.SetNamedValue(L"message", str(reloadErr.empty() ? L"导入后热重载失败" : reloadErr));
            return;
        }
        response.SetNamedValue(L"reloaded", flag(true));
        response.SetNamedValue(L"schemaVersion", num(imp.schemaVersion));
        response.SetNamedValue(L"appVersion", str(winrt::to_hstring(imp.appVersion)));
        response.SetNamedValue(L"checksum", str(winrt::to_hstring(imp.checksum)));
        response.SetNamedValue(L"strippedCount", num(static_cast<double>(imp.strippedSensitiveCount)));
        response.SetNamedValue(L"clipboardRestoredCount", num(static_cast<double>(imp.clipboardRestoredCount)));
        response.SetNamedValue(L"clipboardImageRestoredCount", num(static_cast<double>(imp.clipboardImageRestoredCount)));
        if (!imp.rollbackPath.empty()) response.SetNamedValue(L"rollbackPath", str(imp.rollbackPath.wstring()));
        Array hintArr;
        for (const auto& h : imp.reenterCredentials) {
            Object ho;
            ho.SetNamedValue(L"id", str(winrt::to_hstring(h.id)));
            ho.SetNamedValue(L"titleZh", str(winrt::to_hstring(h.titleZh)));
            ho.SetNamedValue(L"locationZh", str(winrt::to_hstring(h.locationZh)));
            ho.SetNamedValue(L"reasonZh", str(winrt::to_hstring(h.reasonZh)));
            hintArr.Append(ho);
        }
        response.SetNamedValue(L"reenterCredentials", hintArr);
        response.SetNamedValue(L"stateGeneration", num(stateGeneration));
        return;
    } else if (command==L"factoryResetConfig") {
        require(!directory.empty(), L"未启用持久化数据目录");
        auto confVal = value.TryLookup(L"confirmed");
        const bool confirmed = (confVal && confVal.ValueType() == JsonValueType::Boolean && confVal.GetBoolean());
        auto res = backup::factoryResetConfig(directory, confirmed);
        if (!res.success) {
            response.SetNamedValue(L"success", flag(false));
            response.SetNamedValue(L"errorCode", str(winrt::to_hstring(res.error.code)));
            response.SetNamedValue(L"message", str(winrt::to_hstring(res.error.messageZh)));
            return;
        }
        Text reloadErr;
        if (!reloadSettings(&reloadErr, true)) {
            response.SetNamedValue(L"success", flag(false));
            response.SetNamedValue(L"errorCode", str(L"RELOAD_FAILED"));
            response.SetNamedValue(L"message", str(reloadErr.empty() ? L"重置后热重载失败" : reloadErr));
            return;
        }
        response.SetNamedValue(L"reset", flag(true));
        if (!res.rollbackPath.empty()) response.SetNamedValue(L"rollbackPath", str(res.rollbackPath.wstring()));
        response.SetNamedValue(L"stateGeneration", num(stateGeneration));
        return;
    } else if (command==L"collectLogs") {
        Object diag;
        diag.SetNamedValue(L"schemaVersion", num(2));
        diag.SetNamedValue(L"redacted", flag(true));
        diag.SetNamedValue(L"version",str(DOTISLE_VERSION_WSTR));
        diag.SetNamedValue(L"processId",num(GetCurrentProcessId()));
        diag.SetNamedValue(L"generatedAtMs", num(static_cast<double>(unixNowModel() * 1000LL)));
        diag.SetNamedValue(L"dataDirectory",str(utf8ToWideModel(diagnostics::redactSensitiveText(wideToUtf8Model(server.data), 512))));
        diag.SetNamedValue(L"displays",monitors);
        diag.SetNamedValue(L"taskbarMode",flag(config.GetNamedBoolean(L"TaskbarModeEnabled")));
        diag.SetNamedValue(L"invalidSettings",flag(invalidSettings));
        diag.SetNamedValue(L"lastError",error.empty() ? nil() : str(utf8ToWideModel(diagnostics::redactSensitiveText(wideToUtf8Model(error), 512))));
        diag.SetNamedValue(L"errorSummary", errorSummaryJson());
        diag.SetNamedValue(L"recentErrors", recentErrorsJson());
        diag.SetNamedValue(L"ipcStatus", perfDiagnostics());
        Object cfgSnap;
        for (auto pair : config) {
            const std::string k = wideToUtf8Model(pair.Key());
            if (diagnostics::isSensitiveKey(k)) {
                cfgSnap.SetNamedValue(pair.Key(), str(L"[REDACTED]"));
                continue;
            }
            const auto vt = pair.Value().ValueType();
            if (vt == JsonValueType::Boolean || vt == JsonValueType::Number || vt == JsonValueType::Null) {
                cfgSnap.SetNamedValue(pair.Key(), pair.Value());
            } else if (vt == JsonValueType::String) {
                cfgSnap.SetNamedValue(pair.Key(), str(utf8ToWideModel(
                    diagnostics::redactSensitiveText(wideToUtf8Model(pair.Value().GetString()), 256))));
            } else if (vt == JsonValueType::Array) {
                Object arrSummary;
                arrSummary.SetNamedValue(L"count", num(static_cast<double>(pair.Value().GetArray().Size())));
                cfgSnap.SetNamedValue(pair.Key(), arrSummary);
            } else if (vt == JsonValueType::Object) {
                Object objSummary;
                objSummary.SetNamedValue(L"keys", num(static_cast<double>(pair.Value().GetObject().Size())));
                cfgSnap.SetNamedValue(pair.Key(), objSummary);
            }
        }
        diag.SetNamedValue(L"configSnapshot", cfgSnap);
        if (!directory.empty()) {
            auto out = directory / L"dotisle-diagnostics.json";
            try {
                saveJson(out, diag);
                response.SetNamedValue(L"path", str(utf8ToWideModel(
                    diagnostics::redactSensitiveText(wideToUtf8Model(out.wstring()), 512))));
            }
            catch (...) {
                recordRuntimeError(diagnostics::ErrorCategory::Storage, "DIAGNOSTICS_WRITE_FAILED",
                                   L"诊断包写入失败", L"collectLogs");
            }
        }
        response.SetNamedValue(L"diagnostics",diag);
        return;
    } else if (command==L"favorite") {
        auto live = server.live.load();
        auto title = live ? live->title : Text{};
        auto source = live ? live->source : Text{};
        bool invoke = !testPipe() && value.GetNamedBoolean(L"invoke",true);
        auto res = favoriteNeteaseTrack(title,source,invoke);
        response.SetNamedValue(L"success",flag(res.success));
        response.SetNamedValue(L"message",str(res.message));
        return;
    } else if (command==L"historyOpen") {
        pipe_framing::HistoryOpenRequest req{
            wideToUtf8Model(field(value, L"id")),
            wideToUtf8Model(field(value, L"sourceId")),
            wideToUtf8Model(field(value, L"appId")),
        };
        std::string legacyId;
        if (payload && payload.ValueType()==JsonValueType::String) {
            legacyId = wideToUtf8Model(Text(payload.GetString()));
        }
        const std::string resolvedUtf8 = pipe_framing::resolveHistoryOpenSource(
            req, legacyId, [&](std::string_view lookupIdUtf8) -> std::string {
                const Text lookupId = utf8ToWideModel(lookupIdUtf8);
                for (auto item : notifications.history.items) {
                    auto obj = item.GetObject();
                    if (field(obj, L"id") == lookupId) {
                        Text found = field(obj, L"sourceId");
                        if (found.empty()) found = field(obj, L"appId");
                        return wideToUtf8Model(found);
                    }
                }
                return {};
            });
        const Text source = utf8ToWideModel(resolvedUtf8);
        require(!source.empty(),L"未找到可打开的来源应用");
        if (testPipe()) {
            response.SetNamedValue(L"activated",flag(false));
            response.SetNamedValue(L"skippedForTest",flag(true));
            response.SetNamedValue(L"sourceId",str(source));
        } else {
            response.SetNamedValue(L"activated",flag(activateApplication(source)));
            response.SetNamedValue(L"sourceId",str(source));
        }
        return;
    } else if (command==L"imConfigure") {
        require(!invalidSettings,L"设置文件异常，原文件已保留");
        auto next = Object::Parse(config.Stringify());
        auto cfg = imConfigFromSettings(next);
        auto applyBool = [&](std::wstring_view key, bool& dst) {
            if (auto v = value.TryLookup(key); v) {
                require(v.ValueType() == JsonValueType::Boolean, L"IM 聚合参数类型无效");
                dst = v.GetBoolean();
            }
        };
        auto applyInt = [&](std::wstring_view key, int& dst) {
            if (auto v = value.TryLookup(key); v) {
                require(v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber()), L"IM 聚合数值参数无效");
                dst = static_cast<int>(std::lround(v.GetNumber()));
            }
        };
        applyBool(L"enabled", cfg.enabled);
        applyBool(L"uiaReadBody", cfg.uiaReadBody);
        applyBool(L"wechat", cfg.wechat);
        applyBool(L"qq", cfg.qq);
        applyBool(L"discord", cfg.discord);
        applyBool(L"telegram", cfg.telegram);
        applyBool(L"dingtalk", cfg.dingtalk);
        applyBool(L"feishu", cfg.feishu);
        applyBool(L"wecom", cfg.wecom);
        applyInt(L"dedupeWindowSeconds", cfg.dedupeWindowSeconds);
        applyInt(L"uiaTimeoutMs", cfg.uiaTimeoutMs);
        applyInt(L"uiaThrottleMs", cfg.uiaThrottleMs);
        applyInt(L"maxConversations", cfg.maxConversations);
        cfg.normalize();
        next.SetNamedValue(L"ImAggregator", imConfigToJson(cfg));
        next.SetNamedValue(L"WeChatMessageHintsEnabled", flag(cfg.wechat));
        next.SetNamedValue(L"WeComMessageHintsEnabled", flag(cfg.wecom));
        next.SetNamedValue(L"FeishuMessageHintsEnabled", flag(cfg.feishu));
        next.SetNamedValue(L"DingTalkMessageHintsEnabled", flag(cfg.dingtalk));
        saveSettings(next);
        config = next;
        centerSettings = nullptr;
        imAggregator.configure(cfg);
        publish(false);
        SetEvent(server.wake.value);
        response.SetNamedValue(L"imMessages", imSnapshotToJson(imAggregator.snapshot()));
        return;
    } else if (command==L"imRefresh") {
        imAggregator.pollUiaResults();
        auto snap = imAggregator.snapshot();
        if (!testPipe() && snap.config.enabled && snap.config.uiaReadBody) {
            const int64_t nowMs = static_cast<int64_t>(GetTickCount64());
            for (const auto& conv : snap.conversations) {
                if (conv.body.empty()) {
                    imAggregator.requestUiaProbeAsync(conv.id, nowMs);
                }
            }
        }
        response.SetNamedValue(L"imMessages", imSnapshotToJson(imAggregator.snapshot()));
        return;
    } else if (command==L"imFocus") {
        auto id = field(value, L"id");
        if (id.empty() && payload && payload.ValueType() == JsonValueType::String) id = Text(payload.GetString());
        auto platform = field(value, L"platform");
        require(!id.empty() || !platform.empty(), L"缺少目标会话或平台标识");
        if (testPipe()) {
            auto found = !id.empty() ? imAggregator.findConversation(id) : std::nullopt;
            if (!id.empty() && !found.has_value()) {
                response.SetNamedValue(L"success", flag(false));
                response.SetNamedValue(L"focused", flag(false));
                response.SetNamedValue(L"message", str(L"未找到目标会话"));
            } else {
                response.SetNamedValue(L"focused", flag(false));
                response.SetNamedValue(L"skippedForTest", flag(true));
                response.SetNamedValue(L"message", str(L"测试管道下跳过真实窗口置前"));
            }
            response.SetNamedValue(L"imMessages", imSnapshotToJson(imAggregator.snapshot()));
            return;
        }
        auto res = !id.empty() ? imAggregator.focusConversation(id) : imAggregator.focusByAppOrId(platform);
        if (!res.success && !platform.empty()) {
            bool act = activateApplication(platform);
            if (act) res = {true, L"已激活目标 IM 应用"};
        }
        response.SetNamedValue(L"success", flag(res.success));
        response.SetNamedValue(L"focused", flag(res.success));
        response.SetNamedValue(L"message", str(res.message));
        response.SetNamedValue(L"imMessages", imSnapshotToJson(imAggregator.snapshot()));
        return;
    } else if (command==L"imDismiss") {
        auto id = field(value, L"id");
        if (id.empty() && payload && payload.ValueType() == JsonValueType::String) id = Text(payload.GetString());
        bool allFlag = false;
        if (auto v = value.TryLookup(L"all"); v) {
            require(v.ValueType() == JsonValueType::Boolean, L"all 参数类型无效");
            allFlag = v.GetBoolean();
        }
        bool all = allFlag || id.empty();
        if (all) {
            imAggregator.dismissAll();
            if (noticeKind == L"notice") { noticeUntil = 0; noticeKind.clear(); }
        } else {
            imAggregator.dismiss(id);
            if (noticeKind == L"notice" && notice.id == id) { noticeUntil = 0; noticeKind.clear(); }
        }
        publish(false);
        SetEvent(server.wake.value);
        response.SetNamedValue(L"imMessages", imSnapshotToJson(imAggregator.snapshot()));
        return;
    } else if (command==L"notificationSourceIcon") {
        auto source = field(value,L"appId");
        if (source.empty()) source = field(value,L"sourceId");
        require(!source.empty(),L"缺少应用标识");
        auto png = testPipe() ? Text{} : extractAppIconPng(source,32);
        response.SetNamedValue(L"png",str(png));
        response.SetNamedValue(L"available",flag(!png.empty()));
        return;
    } else if (command==L"extensionSetEnabled") {
        require(!invalidSettings,L"设置文件异常，原文件已保留");
        require(value.HasKey(L"enabled") && value.Lookup(L"enabled").ValueType()==JsonValueType::Boolean,L"启用状态无效");
        bool on = value.GetNamedBoolean(L"enabled");
        auto extId = field(value,L"id");
        auto next = Object::Parse(config.Stringify());
        if (extId==L"mail") {
            next.SetNamedValue(L"MailExtensionEnabled",flag(on));
        } else if (extId==L"widgets") {
            next.SetNamedValue(L"WidgetSystemEnabled",flag(on));
        } else if (extId==L"quota") {
            auto q = next.GetNamedObject(L"AiQuotaMonitor",Object{});
            q.SetNamedValue(L"enabled",flag(on));
            next.SetNamedValue(L"AiQuotaMonitor",q);
        } else if (extId==L"calendar") {
            auto cur = calendarConfigFromJson(next);
            cur.enabled = on;
            Object c;
            c.SetNamedValue(L"enabled", flag(cur.enabled));
            c.SetNamedValue(L"refreshMinutes", num(cur.refreshMinutes));
            c.SetNamedValue(L"leadMinutes", num(cur.leadMinutes));
            next.SetNamedValue(L"CalendarSync", c);
        } else if (extId==L"hydration" || extId==L"sedentary") {
            auto rp = next.GetNamedObject(L"ReminderPlugins",Object{});
            auto item = rp.GetNamedObject(extId,Object{});
            item.SetNamedValue(L"enabled",flag(on));
            if (!item.HasKey(L"minutes")) item.SetNamedValue(L"minutes",num(extId==L"hydration" ? 60 : 45));
            rp.SetNamedValue(extId,item);
            next.SetNamedValue(L"ReminderPlugins",rp);
            response.SetNamedValue(L"reminderPlugins",rp);
        } else {
            throw L"扩展不存在";
        }
        saveSettings(next);
        config = next;
        centerSettings = nullptr;
        if (extId==L"quota" && !testPipe()) {
            quotaMonitor.triggerRefresh(config.GetNamedObject(L"AiQuotaMonitor",Object{}),
                                        config.GetNamedArray(L"AiQuotaSources",Array{}), directory, true);
        }
        if (extId==L"calendar" && !testPipe()) {
            auto calCfg = calendarConfigFromJson(config);
            calendarSync.triggerRefresh(calCfg, calendarSourcesFromJson(config, directory, false), directory, true);
        }
        response.SetNamedValue(L"calendarSync", calendarSnapshotJson(calendarSync, config, testPipe() ? Path{} : directory));
        response.SetNamedValue(L"aiQuota",quotaMonitor.snapshot(
            config.GetNamedObject(L"AiQuotaMonitor",Object{}),
            config.GetNamedArray(L"AiQuotaSources",Array{}),
            testPipe() ? Path{} : directory));
        response.SetNamedValue(L"reminderPlugins",config.GetNamedObject(L"ReminderPlugins",Object{}));
    } else if (command==L"reminderPluginConfigure") {
        require(!invalidSettings,L"设置文件异常，原文件已保留");
        auto extId = field(value,L"id");
        require(extId==L"hydration" || extId==L"sedentary",L"提醒扩展不存在");
        auto next = Object::Parse(config.Stringify());
        auto rp = next.GetNamedObject(L"ReminderPlugins",Object{});
        auto item = rp.GetNamedObject(extId,Object{});
        if (value.HasKey(L"enabled")) item.SetNamedValue(L"enabled",flag(value.GetNamedBoolean(L"enabled")));
        if (value.HasKey(L"minutes")) {
            double m = value.GetNamedNumber(L"minutes");
            require(m>=1 && m<=1440,L"提醒间隔须在 1 到 1440 分钟之间");
            item.SetNamedValue(L"minutes",num(m));
        }
        if (value.HasKey(L"goalMl")) {
            double g = std::clamp(value.GetNamedNumber(L"goalMl"),200.,10000.);
            item.SetNamedValue(L"goalMl",num(g));
            item.SetNamedValue(L"dailyGoalMl",num(g));
        }
        if (value.HasKey(L"dailyGoalMl")) {
            double g = std::clamp(value.GetNamedNumber(L"dailyGoalMl"),200.,10000.);
            item.SetNamedValue(L"goalMl",num(g));
            item.SetNamedValue(L"dailyGoalMl",num(g));
        }
        if (value.HasKey(L"servingMl")) item.SetNamedValue(L"servingMl",num(std::clamp(value.GetNamedNumber(L"servingMl"),50.,2000.)));
        rp.SetNamedValue(extId,item);
        next.SetNamedValue(L"ReminderPlugins",rp);
        saveSettings(next);
        config = next;
        centerSettings = nullptr;
        response.SetNamedValue(L"reminderPlugins",rp);
    } else if (command==L"widgetVolume") {
        desktopVolume.apply(static_cast<int>(integer(value,L"step",5,0,10))-5,value.GetNamedBoolean(L"mute",false));
        nextVolume = 0;
    } else if (command==L"hydrationRecord") {
        if (hydrationDate != tasks.today) { hydrationDate = tasks.today; hydrationDrankMl = 0; }
        int serving = 250;
        auto rp = config.GetNamedObject(L"ReminderPlugins",Object{});
        if (rp.HasKey(L"hydration")) serving = static_cast<int>(rp.GetNamedObject(L"hydration").GetNamedNumber(L"servingMl",250.));
        auto saved = Object::Parse(config.Stringify());
        saved.SetNamedValue(L"WaterDate",str(tasks.today));
        saved.SetNamedValue(L"WaterMl",num(hydrationDrankMl + serving));
        require(!invalidSettings,L"设置文件异常");
        saveSettings(saved);
        config = saved;
        centerSettings = nullptr;
        hydrationDrankMl += serving;
        Object hObj;
        hObj.SetNamedValue(L"drankMl",num(hydrationDrankMl));
        response.SetNamedValue(L"hydrationToday",hObj);
        response.SetNamedValue(L"message",str(L"已记录 " + std::to_wstring(serving) + L" mL"));
    } else if (command==L"aiQuotaConfigure" || command==L"aiQuotaRefresh" || command==L"aiQuotaSourceAdd" ||
               command==L"aiQuotaSourceRemove" || command==L"aiQuotaSourceTrigger" || command==L"aiSessionInstallHook") {
        std::wstring replyMsg = L"已更新 AI 额度状态";
        if (command==L"aiQuotaConfigure") {
            require(!invalidSettings,L"设置文件异常，原文件已保留");
            auto next = Object::Parse(config.Stringify());
            auto merged = next.GetNamedObject(L"AiQuotaMonitor",Object{});
            // 逐键合并，避免控制中心局部切换某个 Agent 开关时抹掉其余开关状态
            for (const auto& kv : value) {
                merged.SetNamedValue(kv.Key(), kv.Value());
            }
            next.SetNamedValue(L"AiQuotaMonitor",merged);
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
            if (!testPipe()) {
                quotaMonitor.triggerRefresh(config.GetNamedObject(L"AiQuotaMonitor",Object{}),
                                            config.GetNamedArray(L"AiQuotaSources",Array{}), directory, true);
            }
        } else if (command==L"aiQuotaRefresh") {
            // 若指定 provider（如前端一键「立即检测」），自动启用总开关与对应工具开关后再立即强制读取
            const auto prov = field(value, L"provider");
            if (const auto* info = prov.empty() ? nullptr : ai_quota::findProvider(prov);
                info && info->supportsLocalToggle && info->localSettingKey && info->localSettingKey[0] != L'\0' && !invalidSettings) {
                auto next = Object::Parse(config.Stringify());
                auto merged = next.GetNamedObject(L"AiQuotaMonitor", Object{});
                merged.SetNamedValue(L"enabled", flag(true));
                merged.SetNamedValue(info->localSettingKey, flag(true));
                next.SetNamedValue(L"AiQuotaMonitor", merged);
                saveSettings(next);
                config = next;
                centerSettings = nullptr;
            }
            if (!testPipe()) {
                quotaMonitor.triggerRefresh(config.GetNamedObject(L"AiQuotaMonitor",Object{}),
                                            config.GetNamedArray(L"AiQuotaSources",Array{}), directory, true);
            }
        } else if (command==L"aiSessionInstallHook") {
            // 一键安全幂等配置本地 Agent Hook（Claude Code / Cursor / Gemini CLI），严格拒写损坏 JSON、原子替换并注入 Bearer Token 认证
            const auto tool = field(value, L"tool", L"all");
            if (!ai_hook_install::isSupportedHookTool(std::wstring_view(tool))) {
                response.SetNamedValue(L"success", flag(false));
                response.SetNamedValue(L"errorCode", str(L"UNSUPPORTED_HOOK_TOOL"));
                response.SetNamedValue(L"message", str(L"不支持的 Agent 工具类型，仅支持 claude / cursor / gemini / antigravity / all"));
                response.SetNamedValue(L"aiSessions", aiSessionsToJson(aiSessions));
                return;
            }
            wchar_t upBuf[MAX_PATH]{};
            require(GetEnvironmentVariableW(L"USERPROFILE", upBuf, ARRAYSIZE(upBuf)) > 0, L"无法获取用户目录");
            const std::filesystem::path home(upBuf);
            std::filesystem::path curlConfigPath;
            const std::string hookToken = ai_session::http_security::loadOrCreatePersistedHookToken(directory, &curlConfigPath);
            require(!hookToken.empty() && !curlConfigPath.empty(), L"无法生成本地 Hook 认证令牌");
            const std::string hookCmdUtf8 =
                ai_session::http_security::buildAuthenticatedHookCurlCommand(
                    wideToUtf8Model(curlConfigPath.wstring()), 19876);

            int configuredCount = 0;
            auto installOne = [&](const std::filesystem::path& targetPath, const std::vector<std::string>& events) {
                const auto res = ai_hook_install::installAgentHookConfig(targetPath, events, hookCmdUtf8);
                if (!res.ok) {
                    const std::wstring errW = island::utf8::utf8ToWide(res.errorZh.empty() ? "写入 Hook 配置文件失败，原文件已保留" : res.errorZh);
                    require(false, errW.c_str());
                }
                ++configuredCount;
            };

            if (tool == L"claude" || tool == L"all") {
                installOne(home / L".claude" / L"settings.json", {"PreToolUse", "PostToolUse", "PermissionRequest", "Stop"});
            }
            if (tool == L"cursor" || tool == L"all") {
                installOne(home / L".cursor" / L"hooks.json", {"beforeSubmitPrompt", "beforeShellExecution", "stop"});
            }
            if (tool == L"gemini" || tool == L"antigravity" || tool == L"all") {
                installOne(home / L".gemini" / L"settings.json", {"BeforeTool", "AfterTool"});
            }
            if (configuredCount == 0) {
                response.SetNamedValue(L"success", flag(false));
                response.SetNamedValue(L"message", str(L"未能写入 Hook 配置文件"));
                response.SetNamedValue(L"aiSessions", aiSessionsToJson(aiSessions));
                return;
            }
            // 自动启用 AI 会话监控并启动带 Bearer Token 认证的本地 HTTP Hook 服务（19876）
            if (!invalidSettings) {
                auto next = Object::Parse(config.Stringify());
                auto sm = next.GetNamedObject(L"AiSessionMonitor", Object{});
                sm.SetNamedValue(L"enabled", flag(true));
                next.SetNamedValue(L"AiSessionMonitor", sm);
                saveSettings(next);
                config = next;
                centerSettings = nullptr;
                aiSessions.setConfig(aiSessionConfigFrom(config, !testPipe()));
                if (const auto hookPort = resolveHttpHookPort(testPipe()); hookPort.has_value()) {
                    aiSessions.startHttpHookServer(*hookPort, hookToken);
                }
            }
            replyMsg = L"已一键写入本地 Agent Hook 并启用实时监听";
            response.SetNamedValue(L"success", flag(true));
            response.SetNamedValue(L"aiSessions", aiSessionsToJson(aiSessions));
        } else if (command==L"aiQuotaSourceAdd") {
            require(!invalidSettings,L"设置文件异常，原文件已保留");
            std::wstring err;
            require(AiQuotaMonitor::validateProfile(value,&err), err.empty() ? L"来源配置无效" : err.c_str());
            auto next = Object::Parse(config.Stringify());
            auto list = next.GetNamedArray(L"AiQuotaSources",Array{});
            auto id = field(value,L"id");
            Array updated;
            for (const auto& item : list) {
                if (item.ValueType()==JsonValueType::Object && field(item.GetObject(),L"id")!=id) updated.Append(item);
            }
            Object prof;
            prof.SetNamedValue(L"id",str(id));
            prof.SetNamedValue(L"provider",str(field(value,L"provider")));
            prof.SetNamedValue(L"site",str(field(value,L"site")));
            prof.SetNamedValue(L"name",str(field(value,L"name")));
            if (auto ag = field(value,L"agent"); !ag.empty()) prof.SetNamedValue(L"agent",str(ag));
            updated.Append(prof);
            next.SetNamedValue(L"AiQuotaSources",updated);
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
            if (!testPipe()) {
                quotaMonitor.triggerRefresh(config.GetNamedObject(L"AiQuotaMonitor",Object{}),
                                            config.GetNamedArray(L"AiQuotaSources",Array{}), directory, true);
            }
            replyMsg = L"已添加额度来源";
        } else if (command==L"aiQuotaSourceRemove") {
            require(!invalidSettings,L"设置文件异常，原文件已保留");
            auto id = field(value,L"id");
            require(ai_quota::isValidQuotaSourceId(id), L"来源 ID 格式无效");
            auto next = Object::Parse(config.Stringify());
            auto list = next.GetNamedArray(L"AiQuotaSources",Array{});
            Array updated;
            for (const auto& item : list) {
                if (item.ValueType()==JsonValueType::Object && field(item.GetObject(),L"id")!=id) updated.Append(item);
            }
            next.SetNamedValue(L"AiQuotaSources",updated);
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
            quotaMonitor.removeSource(id, directory);
            replyMsg = L"已移除额度来源";
        } else if (command==L"aiQuotaSourceTrigger") {
            require(!invalidSettings,L"设置文件异常，原文件已保留");
            auto id = field(value,L"id");
            require(ai_quota::isValidQuotaSourceId(id), L"来源 ID 格式无效");
            auto agent = field(value,L"agent");
            auto next = Object::Parse(config.Stringify());
            auto list = next.GetNamedArray(L"AiQuotaSources",Array{});
            Array updated;
            for (const auto& item : list) {
                if (item.ValueType()!=JsonValueType::Object) continue;
                auto o = Object::Parse(item.GetObject().Stringify());
                if (field(o,L"id")==id) {
                    if (agent.empty()) o.Remove(L"agent");
                    else o.SetNamedValue(L"agent",str(agent));
                }
                updated.Append(o);
            }
            next.SetNamedValue(L"AiQuotaSources",updated);
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
            replyMsg = L"余额检测方式已保存";
        }
        response.SetNamedValue(L"aiQuota",quotaMonitor.snapshot(
            config.GetNamedObject(L"AiQuotaMonitor",Object{}),
            config.GetNamedArray(L"AiQuotaSources",Array{}),
            testPipe() ? Path{} : directory));
        response.SetNamedValue(L"message",str(replyMsg));
    } else if (command==L"aiSessionConfigure" || command==L"aiSessionRefresh" ||
               command==L"aiSessionRespond" || command==L"aiSessionFocus") {
        std::wstring replyMsg = L"已更新 AI 会话状态";
        if (command==L"aiSessionConfigure") {
            require(!invalidSettings,L"设置文件异常，原文件已保留");
            auto next = Object::Parse(config.Stringify());
            auto merged = Object{};
            if (auto cur = next.TryLookup(L"AiSessionMonitor"); cur && cur.ValueType() == JsonValueType::Object) {
                merged = cur.GetObject();
            }
            for (const auto& kv : value) {
                auto k = kv.Key();
                auto v = kv.Value();
                if (k == L"enabled" || k == L"claude" || k == L"codex" || k == L"gemini" ||
                    k == L"allowApproval" || k == L"jumpToWindow") {
                    if (v && v.ValueType() == JsonValueType::Boolean) merged.SetNamedValue(k, v);
                } else if (k == L"activeWindowSec") {
                    if (v && v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber())) {
                        double clamped = std::clamp(v.GetNumber(), 30.0, 3600.0);
                        merged.SetNamedValue(k, num(clamped));
                        if (!value.HasKey(L"staleThresholdSec")) {
                            merged.SetNamedValue(L"staleThresholdSec", num(clamped));
                        }
                    }
                } else if (k == L"staleThresholdSec") {
                    if (v && v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber())) {
                        double clamped = std::clamp(v.GetNumber(), 30.0, 3600.0);
                        merged.SetNamedValue(k, num(clamped));
                    }
                } else if (k == L"staleRetentionSec") {
                    if (v && v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber())) {
                        double clamped = std::clamp(v.GetNumber(), 60.0, 7200.0);
                        merged.SetNamedValue(k, num(clamped));
                    }
                } else if (k == L"approvalTimeoutSec") {
                    if (v && v.ValueType() == JsonValueType::Number && std::isfinite(v.GetNumber())) {
                        double clamped = std::clamp(v.GetNumber(), 5.0, 3600.0);
                        merged.SetNamedValue(k, num(clamped));
                    }
                }
            }
            next.SetNamedValue(L"AiSessionMonitor",merged);
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
            const auto prevAiCfg = aiSessions.config();
            const auto nextAiCfg = aiSessionConfigFrom(config, !testPipe());
            aiSessions.setConfig(nextAiCfg);
            if (nextAiCfg.enabled && !prevAiCfg.enabled) {
                const Text hookPipe = testPipe()
                    ? (L"\\\\.\\pipe\\" + server.name + L".AgentHook")
                    : Text(L"\\\\.\\pipe\\DotIsle.AgentHook");
                aiSessions.startHookServer(hookPipe, [this] {
                    aiSessionsDirty.store(true, std::memory_order_relaxed);
                    SetEvent(server.wake.value);
                });
                if (const auto hookPort = resolveHttpHookPort(testPipe()); hookPort.has_value()) {
                    aiSessions.startHttpHookServer(
                        *hookPort,
                        ai_session::http_security::loadOrCreatePersistedHookToken(directory));
                }
            } else if (!nextAiCfg.enabled) {
                aiSessions.stopHookServer();
                aiSessions.stopHttpHookServer();
            }
            aiSessions.triggerAsyncPoll();
            publish(false);
            SetEvent(server.wake.value);
            replyMsg = L"已保存 AI 会话追踪设置";
        } else if (command==L"aiSessionRefresh") {
            aiSessions.triggerAsyncPoll();
            publish(false);
            SetEvent(server.wake.value);
        } else if (command==L"aiSessionRespond") {
            auto sid = winrt::to_string(field(value,L"sessionId"));
            auto act = winrt::to_string(field(value,L"action"));
            auto replyText = winrt::to_string(field(value,L"reply"));
            auto pendingTok = winrt::to_string(field(value,L"pendingToken"));
            auto res = aiSessions.respond(sid, act, replyText, 0, pendingTok);
            auto fb = ai_session::routing::evaluateActionFeedback(
                ai_session::routing::ActionFeedbackKind::Respond, sid, res.ok, res.message);
            replyMsg = Text(winrt::to_hstring(fb.message));
            if (!res.ok) {
                response.SetNamedValue(L"success", flag(false));
            }
            if (fb.shouldPublish) {
                extensionFeedbackId = Text(winrt::to_hstring(fb.feedbackId));
                extensionFeedback = replyMsg;
                extensionFeedbackUntil = GetTickCount64() + fb.durationMs;
                publish(false);
                SetEvent(server.wake.value);
            }
        } else if (command==L"aiSessionFocus") {
            auto sid = winrt::to_string(field(value,L"sessionId"));
            auto res = aiSessions.focusWindow(sid);
            response.SetNamedValue(L"focused", flag(res.ok));
            response.SetNamedValue(L"targetPid", num(static_cast<double>(res.targetPid)));
            auto fb = ai_session::routing::evaluateActionFeedback(
                ai_session::routing::ActionFeedbackKind::Focus, sid, res.ok, res.message);
            replyMsg = Text(winrt::to_hstring(fb.message));
            if (!res.ok) {
                response.SetNamedValue(L"success", flag(false));
            }
            if (fb.shouldPublish) {
                extensionFeedbackId = Text(winrt::to_hstring(fb.feedbackId));
                extensionFeedback = replyMsg;
                extensionFeedbackUntil = GetTickCount64() + fb.durationMs;
                publish(false);
                SetEvent(server.wake.value);
            }
        }
        response.SetNamedValue(L"aiSessions", aiSessionsToJson(aiSessions));
        response.SetNamedValue(L"message", str(replyMsg));
    } else if (command==L"calendarTestSource") {
        calendar::CalendarSource src{};
        src.id = wideToUtf8Model(clean(field(value, L"id"), 64));
        src.name = wideToUtf8Model(clean(field(value, L"name", L"dry-run"), 80));
        src.url = wideToUtf8Model(clean(field(value, L"url"), 2048));
        src.username = wideToUtf8Model(clean(field(value, L"username"), 160));
        auto kindOpt = calendar::parseSourceKind(wideToUtf8Model(clean(field(value, L"kind", L"ics"), 16)));
        require(kindOpt.has_value(), L"日历源类型必须为 ics、caldav 或 file");
        src.kind = *kindOpt;

        std::string secretUtf8 = wideToUtf8Model(field(value, L"secret"));
        if (secretUtf8.empty() && !src.id.empty() && !directory.empty()) {
            std::string savedUser;
            std::string savedSecret;
            if (calendar::loadCalendarCredentialDpapi(directory, src.id, savedUser, savedSecret)) {
                if (src.username.empty()) src.username = savedUser;
                secretUtf8 = std::move(savedSecret);
            }
        }
        auto diag = calendar::testCalendarSourceDryRun(src, secretUtf8, unixNowModel());
        if (!secretUtf8.empty()) SecureZeroMemory(secretUtf8.data(), secretUtf8.size());

        Array stagesArr;
        for (const auto& st : diag.stages) {
            Object so;
            so.SetNamedValue(L"stage", str(utf8ToWideModel(st.stage)));
            so.SetNamedValue(L"ok", flag(st.ok));
            so.SetNamedValue(L"code", str(utf8ToWideModel(st.code)));
            so.SetNamedValue(L"detail", str(utf8ToWideModel(st.detail)));
            so.SetNamedValue(L"latencyMs", num(static_cast<double>(st.latencyMs)));
            stagesArr.Append(so);
        }
        response.SetNamedValue(L"ok", flag(diag.ok));
        response.SetNamedValue(L"stage", str(utf8ToWideModel(diag.stage)));
        response.SetNamedValue(L"code", str(utf8ToWideModel(diag.code)));
        response.SetNamedValue(L"message", str(utf8ToWideModel(diag.message)));
        response.SetNamedValue(L"remediation", str(utf8ToWideModel(diag.remediation)));
        response.SetNamedValue(L"httpStatus", num(static_cast<double>(diag.httpStatus)));
        response.SetNamedValue(L"eventCount", num(static_cast<double>(diag.eventCount)));
        response.SetNamedValue(L"totalLatencyMs", num(static_cast<double>(diag.totalLatencyMs)));
        response.SetNamedValue(L"stages", stagesArr);
    } else if (command==L"calendarConfigure" || command==L"calendarRefresh" ||
               command==L"calendarSourceAdd" || command==L"calendarSourceRemove") {
        std::wstring replyMsg = L"已更新日历同步配置";
        if (command==L"calendarConfigure") {
            require(!invalidSettings, L"设置文件异常，原文件已保留");
            auto next = Object::Parse(config.Stringify());
            auto cur = calendarConfigFromJson(next);
            if (auto v = value.TryLookup(L"enabled"); v && v.ValueType()==JsonValueType::Boolean) {
                cur.enabled = v.GetBoolean();
            }
            if (auto v = value.TryLookup(L"refreshMinutes"); v && v.ValueType()==JsonValueType::Number && std::isfinite(v.GetNumber())) {
                double m = v.GetNumber();
                require(m >= calendar::kMinRefreshMinutes && m <= calendar::kMaxRefreshMinutes, L"刷新间隔须在 1 到 1440 分钟之间");
                cur.refreshMinutes = static_cast<int>(std::lround(m));
            }
            if (auto v = value.TryLookup(L"leadMinutes"); v && v.ValueType()==JsonValueType::Number && std::isfinite(v.GetNumber())) {
                double l = v.GetNumber();
                require(l >= calendar::kMinLeadMinutes && l <= calendar::kMaxLeadMinutes, L"提前提醒阈值须在 1 到 180 分钟之间");
                cur.leadMinutes = static_cast<int>(std::lround(l));
            }
            cur.clamp();
            Object merged;
            merged.SetNamedValue(L"enabled", flag(cur.enabled));
            merged.SetNamedValue(L"refreshMinutes", num(cur.refreshMinutes));
            merged.SetNamedValue(L"leadMinutes", num(cur.leadMinutes));
            next.SetNamedValue(L"CalendarSync", merged);
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
            if (!testPipe()) {
                calendarSync.triggerRefresh(cur, calendarSourcesFromJson(config, directory, false), directory, true);
            }
        } else if (command==L"calendarRefresh") {
            auto calCfg = calendarConfigFromJson(config);
            if (!testPipe()) {
                calendarSync.triggerRefresh(calCfg, calendarSourcesFromJson(config, directory, false), directory, true);
            }
            replyMsg = L"已触发日历同步";
        } else if (command==L"calendarSourceAdd") {
            require(!invalidSettings, L"设置文件异常，原文件已保留");
            auto idW = clean(field(value, L"id"), 64);
            auto nameW = clean(field(value, L"name"), 80);
            auto urlW = clean(field(value, L"url"), 2048);
            auto kindW = clean(field(value, L"kind", L"ics"), 16);
            auto userW = clean(field(value, L"username"), 160);
            auto enVal = value.TryLookup(L"enabled");
            bool srcEnabled = (!enVal || enVal.ValueType() != JsonValueType::Boolean) ? true : enVal.GetBoolean();

            std::string idUtf8 = wideToUtf8Model(idW);
            std::string urlUtf8 = wideToUtf8Model(urlW);
            auto kindOpt = calendar::parseSourceKind(wideToUtf8Model(kindW));
            require(calendar::isValidSourceId(idUtf8), L"日历源 ID 无效");
            require(!nameW.empty(), L"日历源名称不能为空");
            require(kindOpt.has_value(), L"日历源类型必须为 ics、caldav 或 file");
            std::string urlErr;
            if (*kindOpt == calendar::SourceKind::LocalFile) {
                if (!calendar::validateLocalIcsPath(urlUtf8, &urlErr)) {
                    throw L"本地 .ics 日历文件无效或不存在";
                }
            } else {
                urlUtf8 = calendar::normalizeCalendarUrl(urlUtf8);
                urlW = utf8ToWideModel(urlUtf8);
                if (!calendar::validateCalendarUrl(urlUtf8, &urlErr)) {
                    throw L"日历地址不安全或无效（仅允许公网 https:// 或 webcal:// 地址）";
                }
            }

            auto next = Object::Parse(config.Stringify());
            Array updated;
            if (auto listVal = next.TryLookup(L"CalendarSources"); listVal && listVal.ValueType() == JsonValueType::Array) {
                for (const auto& item : listVal.GetArray()) {
                    if (item.ValueType()==JsonValueType::Object && field(item.GetObject(), L"id")!=idW) {
                        updated.Append(item);
                    }
                }
            }
            require(updated.Size() < calendar::kMaxCalendarSources, L"最多可配置 16 个日历源");

            // 若随命令传入凭据，立即使用 Windows DPAPI 加密落盘并立即安全清零临时内存，绝不写入 settings.json
            if (auto secretW = field(value, L"secret"); !secretW.empty() && !directory.empty()) {
                std::string secretUtf8 = wideToUtf8Model(secretW);
                std::string credErr;
                bool saved = calendar::saveCalendarCredentialDpapi(directory, idUtf8, wideToUtf8Model(userW), secretUtf8, &credErr);
                if (!secretUtf8.empty()) SecureZeroMemory(secretUtf8.data(), secretUtf8.size());
                if (!secretW.empty()) SecureZeroMemory(secretW.data(), secretW.size() * sizeof(wchar_t));
                require(saved, L"日历凭据 DPAPI 加密保存失败");
            }

            Object entry;
            entry.SetNamedValue(L"id", str(idW));
            entry.SetNamedValue(L"name", str(nameW));
            entry.SetNamedValue(L"url", str(urlW));
            entry.SetNamedValue(L"kind", str(utf8ToWideModel(calendar::sourceKindToString(*kindOpt))));
            if (!userW.empty()) entry.SetNamedValue(L"username", str(userW));
            entry.SetNamedValue(L"enabled", flag(srcEnabled));
            updated.Append(entry);
            next.SetNamedValue(L"CalendarSources", updated);
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
            if (!testPipe() || *kindOpt == calendar::SourceKind::LocalFile) {
                auto calCfg = calendarConfigFromJson(config);
                if (testPipe() && *kindOpt == calendar::SourceKind::LocalFile) {
                    calendarSync.syncOnceForTesting(calCfg, calendarSourcesFromJson(config, directory, false), directory, unixNowModel());
                } else {
                    calendarSync.triggerRefresh(calCfg, calendarSourcesFromJson(config, directory, false), directory, true);
                }
            }
            replyMsg = L"已保存日历源";
        } else if (command==L"calendarSourceRemove") {
            require(!invalidSettings, L"设置文件异常，原文件已保留");
            auto idW = clean(field(value, L"id"), 64);
            require(!idW.empty(), L"缺少日历源 ID");
            auto next = Object::Parse(config.Stringify());
            Array updated;
            if (auto listVal = next.TryLookup(L"CalendarSources"); listVal && listVal.ValueType() == JsonValueType::Array) {
                for (const auto& item : listVal.GetArray()) {
                    if (item.ValueType()==JsonValueType::Object && field(item.GetObject(), L"id")!=idW) {
                        updated.Append(item);
                    }
                }
            }
            next.SetNamedValue(L"CalendarSources", updated);
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
            calendarSync.removeSource(wideToUtf8Model(idW), directory);
            replyMsg = L"已移除日历源";
        }
        response.SetNamedValue(L"calendarSync", calendarSnapshotJson(calendarSync, config, testPipe() ? Path{} : directory));
        response.SetNamedValue(L"message", str(replyMsg));
    } else if (command==L"mailOtp") {
        auto code = clean(field(value,L"code"),16);
        auto sender = clean(field(value,L"from",L"邮箱验证码"),80);
        if (!code.empty() && config.GetNamedBoolean(L"VerificationCodeEnabled") && config.GetNamedBoolean(L"MailExtensionEnabled")) {
            notice = Activity{};
            notice.card = Card::notice;
            notice.title = sender;
            notice.value = code;
            notice.detail = L"邮箱验证码 · 点击复制";
            noticeKind = L"notice";
            noticeUntil = GetTickCount64()+8000;
            track(L"notice",notice);
        }
    } else if (command==L"mailNotify") {
        auto sender = clean(field(value,L"from",L"新邮件"),64);
        auto subject = clean(field(value,L"subject",L"收到一封新邮件"),100);
        auto snippet = clean(field(value,L"snippet"),120);
        auto account = clean(field(value,L"account"),80);
        if (!subject.empty() && config.GetNamedBoolean(L"MailExtensionEnabled") && allowAlerts()) {
            notice = Activity{};
            notice.card = Card::notice;
            notice.id = L"dotisle:openMail";
            notice.title = sender.empty() ? subject : (sender + L" · " + subject);
            notice.value = L"新邮件";
            if (!snippet.empty()) {
                notice.detail = snippet;
            } else {
                notice.detail = account.empty() ? subject : (subject + L" · " + account);
            }
            noticeKind = L"notice";
            noticeUntil = GetTickCount64()+7500;
            track(L"notice",notice);
        }
    } else if (command==L"settingsMail") {
        Object target;
        target.SetNamedValue(L"page", str(L"mail"));
        showCenter(target);
    } else if (command==L"widgetAdd" || command==L"widgetUpdate" || command==L"widgetRemove" ||
               command==L"widgetLaunch" || command==L"overviewWidgetSet" || command==L"overviewWidgetRemove") {
        require(!invalidSettings,L"设置文件异常，原文件已保留");
        auto next = Object::Parse(config.Stringify());
        const bool overviewEdit = command == L"overviewWidgetSet" || command == L"overviewWidgetRemove";
        auto key = overviewEdit ? L"OverviewWidgets" : L"DesktopWidgets";
        auto list = next.GetNamedArray(key,Array{});
        if (command == L"widgetLaunch") {
            auto id = field(value,L"id");
            require(!id.empty(),L"组件 ID 无效");
            for (const auto& widgets : {list, next.GetNamedArray(L"OverviewWidgets",Array{})}) {
                auto index = locate(widgets,id);
                if (index == widgets.Size()) continue;
                auto item = widgets.GetObjectAt(index);
                require(field(item,L"kind") == L"launcher",L"该组件不支持启动");
                auto target = field(widgetOptions(item),L"target");
                launch_security::LaunchTargetPolicy launchPolicy{};
                launchPolicy.allowHttps = true;
                launchPolicy.allowMailto = false;
                launchPolicy.allowLocalPath = true;
                launchPolicy.blockDangerousExtensions = true;
                const auto check = launch_security::ValidateLaunchTarget(std::wstring_view(target), launchPolicy);
                if (!check.ok) {
                    recordRuntimeError(diagnostics::ErrorCategory::Widget, "LAUNCH_TARGET_BLOCKED",
                                       check.errorWide, L"widgetLaunch");
                    throw L"快捷入口目标不安全，已拦截启动";
                }
                if (check.kind == launch_security::LaunchTargetKind::LocalPath) {
                    std::error_code ec;
                    require(std::filesystem::exists(Path(target), ec) && !ec, L"快捷入口目标不存在");
                }
                const auto execRes = reinterpret_cast<INT_PTR>(ShellExecuteW(window,L"open",target.c_str(),nullptr,nullptr,SW_SHOWNORMAL));
                if (execRes <= 32) {
                    recordRuntimeError(diagnostics::ErrorCategory::Widget, "LAUNCH_EXECUTE_FAILED",
                                       L"ShellExecuteW 启动快捷入口失败", L"widgetLaunch");
                    throw L"无法打开快捷入口";
                }
                return;
            }
            throw L"组件已移除";
        }
        if (overviewEdit) {
            const auto id = field(value,L"id"), kind = field(value,L"kind");
            require(!id.empty() || !kind.empty(),L"请指定组件 ID 或类型");
            if (command == L"overviewWidgetSet") require(!kind.empty(),L"请指定组件类型");
            Array remaining;
            Text existingID;
            for (auto raw : list) {
                auto item = raw.GetObject();
                bool match = !id.empty() ? field(item,L"id") == id : field(item,L"kind") == kind;
                if (match) existingID = field(item,L"id");
                else remaining.Append(item);
            }
            list = remaining;
            if (command == L"overviewWidgetSet") {
                Object item;
                item.SetNamedValue(L"kind",str(kind));
                item.SetNamedValue(L"id",str(!id.empty() ? id : !existingID.empty() ? existingID : uniqueId(L"overview-")));
                item.SetNamedValue(L"config",value.GetNamedObject(L"config"));
                list.Append(item);
            }
        }
        if (command==L"widgetAdd") {
            require(list.Size()<48,L"最多添加 48 个桌面组件");
            Object item = Object::Parse(value.Stringify());
            auto id = field(item,L"id");
            if (id.empty()) { id = uniqueId(L"w-"); item.SetNamedValue(L"id",str(id)); }
            if (!item.HasKey(L"hidden")) item.SetNamedValue(L"hidden",flag(false));
            list.Append(item);
            response.SetNamedValue(L"id",str(id));
        } else if (command==L"widgetUpdate") {
            auto id = field(value,L"id");
            require(!id.empty() && locate(list,id)<list.Size(),L"组件已移除");
            for (unsigned i = 0; i < list.Size(); ++i) {
                auto existing = list.GetObjectAt(i);
                if (field(existing,L"id")==id) {
                    for (auto pair : value) {
                        if (pair.Key()==L"configPatch") {
                            auto options=widgetOptions(existing);
                            for (auto change : pair.Value().GetObject()) options.SetNamedValue(change.Key(),change.Value());
                            existing.SetNamedValue(L"config",options);
                        } else existing.SetNamedValue(pair.Key(),pair.Value());
                    }
                    existing.SetNamedValue(L"revision",num(existing.GetNamedNumber(L"revision",0)+1));
                    list.SetAt(i, existing);
                    break;
                }
            }
        } else if (command==L"widgetRemove") {
            auto id = field(value,L"id");
            if (id.empty() && payload && payload.ValueType()==JsonValueType::String) id = Text(payload.GetString());
            for (unsigned i = 0; i < list.Size(); ++i) {
                if (field(list.GetObjectAt(i),L"id")==id) { list.RemoveAt(i); break; }
            }
        }
        next.SetNamedValue(key,list);
        saveSettings(next);
        config = next;
        refreshWidgetSources();
        centerSettings = nullptr;
        response.SetNamedValue(overviewEdit ? L"overviewWidgets" : L"desktopWidgets",list);
    } else if (command==L"widgetPeekToggle") {
        ++widgetPeekPulse;
        markStateChanged();
        response.SetNamedValue(L"widgetPeekPulse", num(static_cast<double>(widgetPeekPulse)));
    } else if (command==L"neteaseEnableSilent") {
        response.SetNamedValue(L"message",str(L"请使用 --remote-debugging-port=9223 启动网易云音乐以启用精确进度同步"));
    } else if (command==L"wechatWarningConfirm" || command==L"wechatWarningCancel" || command==L"wechatWarningOpen") {
        if (command==L"wechatWarningConfirm") {
            require(!invalidSettings,L"设置文件异常，原文件已保留");
            auto next = Object::Parse(config.Stringify());
            next.SetNamedValue(L"WeChatTaskbarWarningAccepted",flag(true));
            next.SetNamedValue(L"WeChatMessageHintsEnabled",flag(true));
            auto imCfg = imConfigFromSettings(next);
            imCfg.wechat = true;
            imCfg.normalize();
            next.SetNamedValue(L"ImAggregator", imConfigToJson(imCfg));
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
            imAggregator.configure(imCfg);
        }
    } else if (command==L"gesturePractice") {
        auto next = Object::Parse(config.Stringify());
        next.SetNamedValue(L"GesturePracticeSeen",flag(true));
        saveSettings(next);
        config = next;
        centerSettings = nullptr;
    } else if (command==L"updateChannel" || command==L"updateSource" || command==L"updateCheck" ||
               command==L"updateDownload" || command==L"updateCancel" || command==L"updateInstall" ||
               command==L"updateReview" || command==L"updateSkip" || command==L"updateUnskip") {
        auto curCh = field(config,L"UpdateChannel",L"stable");
        auto curSrc = field(config,L"UpdateSource",L"gitcode");
        if (command==L"updateChannel") {
            require(!invalidSettings,L"设置文件异常，原文件已保留");
            auto ch = payload && payload.ValueType()==JsonValueType::String ? Text(payload.GetString()) : field(value,L"channel",L"stable");
            require(ch==L"stable" || ch==L"beta",L"无效更新渠道");
            auto next = Object::Parse(config.Stringify());
            next.SetNamedValue(L"UpdateChannel",str(ch));
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
            response.SetNamedValue(L"updateChannel",str(ch));
            response.SetNamedValue(L"message",str(ch==L"beta" ? L"已切换至测试版渠道" : L"已切换至正式版渠道"));
        } else if (command==L"updateSource") {
            require(!invalidSettings,L"设置文件异常，原文件已保留");
            auto src = payload && payload.ValueType()==JsonValueType::String ? Text(payload.GetString()) : field(value,L"source",L"gitcode");
            require(src==L"gitcode" || src==L"gitee" || src==L"github",L"无效更新源");
            auto next = Object::Parse(config.Stringify());
            next.SetNamedValue(L"UpdateSource",str(src));
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
            response.SetNamedValue(L"updateSource",str(src));
            response.SetNamedValue(L"message",str(L"更新源已切换"));
        } else if (command==L"updateCheck") {
            updateScheduler.markChecked(GetTickCount64());
            updater.checkAsync(curCh, curSrc);
            response.SetNamedValue(L"softwareUpdate",updater.snapshot());
            response.SetNamedValue(L"message",str(L"正在检查更新…"));
        } else if (command==L"updateDownload") {
            updater.downloadAsync(curCh, curSrc);
            response.SetNamedValue(L"softwareUpdate",updater.snapshot());
            response.SetNamedValue(L"message",str(L"已开始下载更新"));
        } else if (command==L"updateCancel") {
            updater.cancel();
            response.SetNamedValue(L"softwareUpdate",updater.snapshot());
            response.SetNamedValue(L"message",str(L"已取消更新"));
        } else if (command==L"updateSkip") {
            auto targetVer = payload && payload.ValueType()==JsonValueType::String ? Text(payload.GetString()) : field(value,L"version");
            const bool ok = updater.skip(std::move(targetVer));
            response.SetNamedValue(L"success",flag(ok));
            response.SetNamedValue(L"skipped",flag(ok));
            response.SetNamedValue(L"softwareUpdate",updater.snapshot());
            response.SetNamedValue(L"message",str(ok ? L"已跳过此次更新" : L"当前正在检查、下载或安装更新，无法跳过"));
        } else if (command==L"updateUnskip") {
            const bool ok = updater.unskip();
            response.SetNamedValue(L"success",flag(ok));
            response.SetNamedValue(L"unskipped",flag(ok));
            response.SetNamedValue(L"softwareUpdate",updater.snapshot());
            response.SetNamedValue(L"message",str(ok ? L"已恢复此次更新" : L"当前正在检查、下载或安装更新，无法恢复"));
        } else if (command==L"updateReview") {
            auto notes = updater.releaseNotesReply();
            response.SetNamedValue(L"version",notes.Lookup(L"version"));
            response.SetNamedValue(L"channel",notes.Lookup(L"channel"));
            response.SetNamedValue(L"source",notes.Lookup(L"source"));
            response.SetNamedValue(L"releaseNotes",notes.Lookup(L"releaseNotes"));
        } else if (command==L"updateInstall") {
            wchar_t selfPath[32768]{};
            GetModuleFileNameW(nullptr, selfPath, ARRAYSIZE(selfPath));
            std::wstring msg;
            bool started = updater.launchInstall(Path(selfPath).parent_path(), msg);
            if (!started && msg.empty()) {
                msg = L"无法启动更新安装程序，请稍后重试";
            }
            response.SetNamedValue(L"success", flag(started));
            response.SetNamedValue(L"softwareUpdate",updater.snapshot());
            response.SetNamedValue(L"message",str(msg));
            if (started && window) PostMessageW(window, WM_CLOSE, 0, 0);
        }
    } else if (command==L"weatherSetCity" || command==L"weatherLocate" || command==L"weatherRefresh") {
        auto city = clean(field(value,L"city"),100);
        if (command==L"weatherSetCity") {
            require(!invalidSettings,L"设置文件异常，原文件已保留");
            require(!city.empty(),L"请输入城市名称");
            bool hasDigit = false, hasCjk = false, hasLetter = false;
            for (wchar_t ch : city) {
                if (ch >= L'0' && ch <= L'9') hasDigit = true;
                else if (ch >= 0x4E00 && ch <= 0x9FFF) hasCjk = true;
                else if ((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z')) hasLetter = true;
            }
            require(!hasDigit && (hasCjk || hasLetter) && city.size() <= 32, L"请输入有效的城市名称（不能包含数字或乱码）");
            auto next = Object::Parse(config.Stringify());
            next.SetNamedValue(L"WeatherCity",str(city));
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
        } else if (!city.empty()) {
            auto next = Object::Parse(config.Stringify());
            next.SetNamedValue(L"WeatherCity",str(city));
            saveSettings(next);
            config = next;
            centerSettings = nullptr;
        }
        refreshWidgetSources();
        weather.select(weatherCity(),true);
        weather.poll(GetTickCount64());
        for (auto& [name,source] : otherCities) {
            source.select(name,true);
            source.poll(GetTickCount64());
        }
        response.SetNamedValue(L"city",str(weatherCity()));
    } else if (command==L"updatePersistent") {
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
        saveSettings(next);
        config = next;
        centerSettings = nullptr;
        response.SetNamedValue(L"message", str(L"常驻模式配置已保存"));
    } else if (command==L"toggleMicMute") {
        bool nextMuted = metrics.micMuted;
        if (toggleSystemMicMute(nextMuted)) {
            metrics.micMuted = nextMuted;
            cacheTracker.markDirty(ipc_cache::SnapshotDomain::Telemetry);
        }
        response.SetNamedValue(L"micMuted", flag(metrics.micMuted));
    } else if (command==L"identifyMonitors") {
        if (!testPipe()) {
            require(window && PostMessageW(window, Settings::identifyMonitors, 0, 0), L"无法发送屏幕识别请求");
        }
        response.SetNamedValue(L"identified", flag(true));
        response.SetNamedValue(L"durationMs", num(2000.0));
        response.SetNamedValue(L"message", str(L"已发送屏幕识别请求，编号将显示 2 秒"));
    } else if (command==L"hotkeyStatus") {
        hotkey_engine::HotkeyConfigMap curCfg;
        hotkey_engine::HotkeyRegistrationReport curRep;
        {
            std::scoped_lock lock(server.hotkeyLock);
            curCfg = server.desiredHotkeys;
            curRep = server.hotkeyReport;
        }
        response.SetNamedValue(L"islandHotkeys", hotkeyReportToJson(curCfg, curRep));
    } else if (command==L"hotkeyUpdate" || command==L"hotkeyReset") {
        require(!invalidSettings, L"设置文件异常，原文件已保留");
        const auto prevCfg = hotkeyConfigFromSettings(config);
        auto nextCfg = (command == L"hotkeyReset") ? hotkey_engine::HotkeyConfigMap::defaults() : prevCfg;
        const std::string quickKey = winrt::to_string(field(config, L"QuickReminderHotkey"));
        if (command == L"hotkeyUpdate") {
            if (auto bVal = value.TryLookup(L"bindings"); bVal && bVal.ValueType() == JsonValueType::Object) {
                auto bObj = bVal.GetObject();
                for (auto pair : bObj) {
                    const std::string actKey = winrt::to_string(pair.Key());
                    auto act = hotkey_engine::parseActionId(actKey);
                    if (!act) {
                        response.SetNamedValue(L"success", flag(false));
                        response.SetNamedValue(L"errorCode", str(L"UNKNOWN_ACTION"));
                        response.SetNamedValue(L"message", str(L"未知的热键动作 ID"));
                        return;
                    }
                    if (!pair.Value() || pair.Value().ValueType() != JsonValueType::String) {
                        response.SetNamedValue(L"success", flag(false));
                        response.SetNamedValue(L"errorCode", str(L"INVALID_FIELD_TYPE"));
                        response.SetNamedValue(L"message", str(L"热键值必须为字符串"));
                        return;
                    }
                    nextCfg.set(*act, winrt::to_string(pair.Value().GetString()));
                }
            } else {
                const std::string actKey = winrt::to_string(field(value, L"action"));
                auto act = hotkey_engine::parseActionId(actKey);
                if (!act) {
                    response.SetNamedValue(L"success", flag(false));
                    response.SetNamedValue(L"errorCode", str(L"UNKNOWN_ACTION"));
                    response.SetNamedValue(L"message", str(L"缺少有效的热键动作 ID（action 或 bindings）"));
                    return;
                }
                auto hkVal = value.TryLookup(L"hotkey");
                if (!hkVal || hkVal.ValueType() != JsonValueType::String) {
                    response.SetNamedValue(L"success", flag(false));
                    response.SetNamedValue(L"errorCode", str(L"INVALID_FIELD_TYPE"));
                    response.SetNamedValue(L"message", str(L"hotkey 字段必须为字符串（空字符串表示禁用）"));
                    return;
                }
                nextCfg.set(*act, winrt::to_string(hkVal.GetString()));
            }
        }
        const auto validation = hotkey_engine::validateBindings(nextCfg, quickKey);
        if (!validation.ok) {
            response.SetNamedValue(L"success", flag(false));
            response.SetNamedValue(L"errorCode", str(winrt::to_hstring(validation.errorCode)));
            if (!validation.actionId.empty()) response.SetNamedValue(L"actionId", str(winrt::to_hstring(validation.actionId)));
            if (!validation.conflictActionId.empty()) response.SetNamedValue(L"conflictHotkeyId", str(winrt::to_hstring(validation.conflictActionId)));
            response.SetNamedValue(L"message", str(winrt::to_hstring(validation.messageZh)));
            return;
        }
        const auto report = applyHotkeysOnHost(server, window, validation.canonicalConfig, quickKey, true);
        if (!report.allSucceeded) {
            response.SetNamedValue(L"success", flag(false));
            response.SetNamedValue(L"errorCode", str(winrt::to_hstring(report.errorCode)));
            if (!report.conflictHotkeyId.empty()) response.SetNamedValue(L"conflictHotkeyId", str(winrt::to_hstring(report.conflictHotkeyId)));
            response.SetNamedValue(L"message", str(winrt::to_hstring(report.messageZh)));
            response.SetNamedValue(L"islandHotkeys", hotkeyReportToJson(prevCfg, report));
            return;
        }
        auto next = Object::Parse(config.Stringify());
        next.SetNamedValue(L"IslandHotkeys", hotkeyConfigToJson(validation.canonicalConfig));
        try {
            saveSettings(next);
        } catch (...) {
            applyHotkeysOnHost(server, window, prevCfg, quickKey, false);
            throw;
        }
        config = next;
        centerSettings = nullptr;
        markStateChanged();
        response.SetNamedValue(L"islandHotkeys", hotkeyReportToJson(validation.canonicalConfig, report));
        response.SetNamedValue(L"message", str(command == L"hotkeyReset" ? L"全局热键已恢复默认" : L"全局热键已更新"));
    } else if (command==L"usbList") {
        auto dispatcher = usb_system::makeWin32UsbDispatcher();
        auto drives = dispatcher.listRemovableDrives();
        Array arr;
        for (const auto& d : drives) arr.Append(usbDriveToJson(d));
        response.SetNamedValue(L"drives", arr);
        response.SetNamedValue(L"count", num(static_cast<double>(drives.size())));
    } else if (command==L"usbEject" || command==L"usbOpen") {
        std::string driveStr;
        if (payload && payload.ValueType() == JsonValueType::String) {
            driveStr = winrt::to_string(payload.GetString());
        } else {
            driveStr = winrt::to_string(field(value, L"drive"));
        }
        auto dispatcher = usb_system::makeWin32UsbDispatcher();
        auto res = (command == L"usbEject") ? dispatcher.eject(driveStr) : dispatcher.openDrive(driveStr);
        writeUsbActionResultToJson(res, response);
    } else if (command==L"systemToggleStatus") {
        auto dispatcher = usb_system::makeWin32SystemToggleDispatcher();
        const auto targetW = field(value, L"target");
        if (!targetW.empty()) {
            auto parsed = usb_system::parseSystemToggleTarget(winrt::to_string(targetW));
            if (!parsed) {
                response.SetNamedValue(L"success", flag(false));
                response.SetNamedValue(L"errorCode", str(L"INVALID_TARGET"));
                response.SetNamedValue(L"message", str(L"不支持的系统开关目标"));
                return;
            }
            response.SetNamedValue(L"toggle", toggleStatusToJson(dispatcher.query(*parsed)));
        } else {
            Array arr;
            for (const auto& st : dispatcher.queryAll()) {
                arr.Append(toggleStatusToJson(st));
            }
            response.SetNamedValue(L"toggles", arr);
        }
    } else if (command==L"systemToggle") {
        const std::string target = winrt::to_string(field(value, L"target"));
        std::string mode = winrt::to_string(field(value, L"action"));
        if (mode.empty()) {
            if (auto en = value.TryLookup(L"enabled"); en && en.ValueType() == JsonValueType::Boolean) {
                mode = en.GetBoolean() ? "enable" : "disable";
            } else {
                mode = "toggle";
            }
        }
        auto dispatcher = usb_system::makeWin32SystemToggleDispatcher();
        auto res = dispatcher.execute(target, mode);
        if (res.ok && res.target == "micMute" && res.currentEnabled.has_value()) {
            metrics.micMuted = *res.currentEnabled;
            cacheTracker.markDirty(ipc_cache::SnapshotDomain::Telemetry);
        }
        writeToggleResultToJson(res, response);
    } else if (command==L"audioOutputList") {
        auto dispatcher = makeWin32AudioOutputDispatcher();
        auto devicesList = dispatcher.listOutputDevices();
        Array arr;
        for (const auto& d : devicesList) {
            Object item;
            item.SetNamedValue(L"id", str(utf8ToWideModel(d.id)));
            item.SetNamedValue(L"name", str(utf8ToWideModel(d.name)));
            item.SetNamedValue(L"isDefaultConsole", flag(d.isDefaultConsole));
            item.SetNamedValue(L"isDefaultMultimedia", flag(d.isDefaultMultimedia));
            item.SetNamedValue(L"isDefaultCommunications", flag(d.isDefaultCommunications));
            item.SetNamedValue(L"active", flag(d.active));
            arr.Append(item);
        }
        response.SetNamedValue(L"devices", arr);
        response.SetNamedValue(L"count", num(static_cast<double>(devicesList.size())));
    } else if (command==L"audioOutputSwitch") {
        const std::string devId = wideToUtf8Model(field(value, L"deviceId"));
        auto dispatcher = makeWin32AudioOutputDispatcher();
        const auto res = dispatcher.switchDefaultOutput(devId);
        response.SetNamedValue(L"success", flag(res.ok));
        response.SetNamedValue(L"deviceId", str(utf8ToWideModel(res.deviceId)));
        response.SetNamedValue(L"deviceName", str(utf8ToWideModel(res.deviceName)));
        if (!res.errorCode.empty()) response.SetNamedValue(L"errorCode", str(utf8ToWideModel(res.errorCode)));
        response.SetNamedValue(L"hresult", num(static_cast<double>(res.hresult)));
        response.SetNamedValue(L"message", str(utf8ToWideModel(res.messageZh)));
    } else if (command==L"bluetoothDeviceList") {
        auto dispatcher = usb_system::makeWin32BluetoothDeviceDispatcher();
        auto btDevices = dispatcher.listPairedDevices();
        Array arr;
        for (const auto& d : btDevices) {
            Object item;
            item.SetNamedValue(L"id", str(utf8ToWideModel(d.id)));
            item.SetNamedValue(L"name", str(utf8ToWideModel(d.name)));
            item.SetNamedValue(L"address", str(utf8ToWideModel(d.address)));
            item.SetNamedValue(L"paired", flag(d.paired));
            item.SetNamedValue(L"connected", flag(d.connected));
            item.SetNamedValue(L"isAudio", flag(d.isAudio));
            item.SetNamedValue(L"isBle", flag(d.isBle));
            item.SetNamedValue(L"batteryPercent", num(static_cast<double>(d.batteryPercent)));
            arr.Append(item);
        }
        response.SetNamedValue(L"devices", arr);
        response.SetNamedValue(L"count", num(static_cast<double>(btDevices.size())));
    } else if (command==L"bluetoothDeviceControl") {
        const std::string devId = wideToUtf8Model(field(value, L"deviceId"));
        std::string action = wideToUtf8Model(field(value, L"action"));
        if (action.empty()) action = "toggle";
        auto dispatcher = usb_system::makeWin32BluetoothDeviceDispatcher();
        const auto res = dispatcher.execute(devId, action);
        response.SetNamedValue(L"success", flag(res.ok));
        response.SetNamedValue(L"deviceId", str(utf8ToWideModel(res.deviceId)));
        response.SetNamedValue(L"deviceName", str(utf8ToWideModel(res.deviceName)));
        response.SetNamedValue(L"previousConnected", flag(res.previousConnected));
        response.SetNamedValue(L"currentConnected", flag(res.currentConnected));
        if (!res.errorCode.empty()) response.SetNamedValue(L"errorCode", str(utf8ToWideModel(res.errorCode)));
        response.SetNamedValue(L"systemError", num(static_cast<double>(res.systemError)));
        response.SetNamedValue(L"message", str(utf8ToWideModel(res.messageZh)));
    } else if (command==L"moduleRefresh" || command==L"moduleStage" || command==L"moduleCancel" ||
               command==L"moduleRollback" || command==L"moduleApply") {
        const Path appDir = currentModuleAppDir();
        const Path& dataDir = directory;
        module_mgmt::CommandOutcome outcome{};
        if (command==L"moduleRefresh") {
            moduleManager.refresh(appDir, dataDir);
            outcome = {true, moduleManager.state().message, false};
        } else if (command==L"moduleStage") {
            const std::string idUtf8 = wideToUtf8Model(field(value, L"id"));
            const Text srcPath = field(value, L"path");
            outcome = module_mgmt::stageInspected(moduleManager, appDir, dataDir, idUtf8, Path(srcPath));
            if (!outcome.success) moduleManager.markFailed(outcome.messageZh);
        } else if (command==L"moduleCancel") {
            outcome = moduleManager.cancel(appDir, dataDir);
        } else if (command==L"moduleRollback") {
            const std::string idUtf8 = wideToUtf8Model(field(value, L"id"));
            if (dataDir.empty()) {
                outcome = moduleManager.rollback(appDir, dataDir, idUtf8);
            } else {
                const auto bak = module_mgmt::ModuleManager::backupPath(dataDir, idUtf8);
                const auto identity = module_mgmt::inspectModuleDll(bak, idUtf8, false);
                if (!identity.valid) {
                    outcome = {false, "未找到该模块的有效上一版本备份", false};
                    moduleManager.markFailed(outcome.messageZh);
                } else {
                    outcome = moduleManager.rollback(appDir, dataDir, idUtf8);
                }
            }
        } else if (command==L"moduleApply") {
            DWORD callerSettingsPid = 0;
            if (auto pv = value.TryLookup(L"callerSettingsPid"); pv && pv.ValueType() == JsonValueType::Number) {
                callerSettingsPid = static_cast<DWORD>(
                    module_mgmt::parseCallerSettingsPid(pv.GetNumber(), static_cast<uint32_t>(GetCurrentProcessId())));
            }
            outcome = moduleManager.apply(appDir, dataDir, testPipe());
            if (outcome.success && outcome.shouldExitForApply) {
                if (!launchModuleApplyHelper(callerSettingsPid)) {
                    outcome.success = false;
                    outcome.shouldExitForApply = false;
                    outcome.messageZh = "无法启动模块安装助手";
                }
            }
        }
        cacheTracker.markDirty(ipc_cache::SnapshotDomain::Settings);
        response.SetNamedValue(L"success", flag(outcome.success));
        response.SetNamedValue(L"message", str(winrt::to_hstring(outcome.messageZh)));
        response.SetNamedValue(L"moduleManagement", moduleManagementToJson(moduleManager.state()));
        response.SetNamedValue(L"moduleVersions", moduleVersionsToJson(moduleManager.state()));
        response.SetNamedValue(L"shouldExitForApply", flag(outcome.shouldExitForApply));
    } else if (command==L"focusResume") session(false,value,response);
    else if (command==L"focusResumeDismiss") resume = nullptr;
    else if (command==L"osdPreview" || command==L"notificationPreview" || command==L"devicePreview") preview(command,value);
    else throw L"当前原生版不支持该命令";
    publish(command!=L"pageSeen" && command!=L"settings");
    SetEvent(server.wake.value);
}

void Model::hotkey() {
    if (binding.pressed() &&
        fullscreen::allowQuickOpen({enabled, server.manual.load(), server.locked.load(), server.fullscreenSuppressed.load()})) {
        PostMessageW(window,Settings::quickOpen,0,0);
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
            if (event.command.starts_with(L"workbench")) {
                workbenchInput(event);
            } else if (event.command==L"quickParse" || event.command==L"quickSave") {
                auto reply = std::make_shared<Settings::QuickReply>();
                reply->request = static_cast<unsigned>(event.revision);
                try {
                    require(fullscreen::allowQuickOpen({enabled, server.manual.load(), server.locked.load(), server.fullscreenSuppressed.load()}),L"当前无法添加提醒");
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
                        const Text category(focus_timer::soundCategoryForKind(delivered.kind));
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
                fullscreen::RuntimeGateInput osdGate{};
                osdGate.enabled = enabled;
                osdGate.manualHidden = server.manual.load();
                osdGate.sessionLocked = server.locked.load();
                osdGate.suppressedByFullscreen = server.fullscreenSuppressed.load();
                osdGate.osdEnabled = server.osdEnabled.load();
                if (!fullscreen::allowOsd(osdGate)) continue;
                value.SetNamedValue(L"kind",str(event.command));
                value.SetNamedValue(L"on",flag(event.id==L"on"));
                preview(L"osdPreview",value);
                notice.detail = L"系统状态";
                noticeUntil = GetTickCount64()+2500;
                publish(true);
            }
            else if (event.command==L"devicesReset") devices.stop();
            else if (event.command==L"devicesChanged") devices.dirty();
            else if (event.command==L"dismissNotice") {
                if (noticeKind == L"notice" && notice.systemNotificationId != 0 && !testPipe()) {
                    notifications.dismissSystemNotification(notice.systemNotificationId);
                }
                notice.systemNotificationId = 0;
                noticeUntil = 0;
                noticeKind.clear();
                publish(false);
            }
            else if (event.command==L"idleWheelNext" || event.command==L"idleWheelPrev") {
                idleEngine.wheelStep(event.command == L"idleWheelNext" ? 1 : -1);
                publish(false);
            }
            else if (event.command==L"sideDockSnap") {
                if (!invalidSettings) {
                    const auto payload = mm_runtime::parseDockCommandPayload(event.id);
                    auto sd = config.GetNamedObject(L"sideDock", Object{});
                    sd.SetNamedValue(L"edge", str(payload.primaryValue == L"Right" ? L"Right" : L"Left"));
                    if (event.revision >= 0.0 && event.revision <= 1.0) sd.SetNamedValue(L"yRatio", num(event.revision));
                    config.SetNamedValue(L"sideDock", sd);
                    config.SetNamedValue(L"dockMode", str(L"Side"));
                    config.SetNamedValue(L"TaskbarModeEnabled", flag(false));
                    config.SetNamedValue(L"Floating", flag(false));
                    if (!payload.targetDisplayId.empty()) {
                        const auto list = displays();
                        for (const auto& scr : list) {
                            if (scr.id == payload.targetDisplayId || scr.device == payload.targetDisplayId) {
                                config.SetNamedValue(L"Display", str(scr.id));
                                break;
                            }
                        }
                    }
                    saveSettings(config);
                    invalidateSettingsSnapshot();
                    publish(true);
                }
            }
            else if (event.command==L"taskbarSnap") {
                if (!invalidSettings) {
                    const auto payload = mm_runtime::parseDockCommandPayload(event.id);
                    config.SetNamedValue(L"dockMode", str(L"Taskbar"));
                    config.SetNamedValue(L"TaskbarModeEnabled", flag(true));
                    config.SetNamedValue(L"Floating", flag(false));
                    if (event.revision >= 0.0 && event.revision <= 100.0) {
                        const double pct = std::clamp(event.revision, 0.0, 100.0);
                        config.SetNamedValue(L"TaskbarPosition", num(pct));
                        config.SetNamedValue(L"TaskbarDockAlign", str(L"Free"));
                        auto tb = config.GetNamedObject(L"taskbar", Object{});
                        tb.SetNamedValue(L"positionPct", num(pct));
                        tb.SetNamedValue(L"alignMode", str(L"Free"));
                        config.SetNamedValue(L"taskbar", tb);
                    }
                    if (!payload.targetDisplayId.empty()) {
                        const auto list = displays();
                        for (const auto& scr : list) {
                            if (scr.id == payload.targetDisplayId || scr.device == payload.targetDisplayId) {
                                config.SetNamedValue(L"Display", str(scr.id));
                                break;
                            }
                        }
                    }
                    saveSettings(config);
                    invalidateSettingsSnapshot();
                    publish(true);
                }
            }
            else if (event.command==L"sideDockDetach" || event.command==L"sideDockToTop") {
                if (!invalidSettings) {
                    const auto payload = mm_runtime::parseDockCommandPayload(event.id);
                    config.SetNamedValue(L"dockMode", str(L"Top"));
                    config.SetNamedValue(L"TaskbarModeEnabled", flag(false));
                    if (event.command==L"sideDockToTop" && event.revision >= 0.05 && event.revision <= 0.95) {
                        config.SetNamedValue(L"CenterX", num(event.revision));
                    }
                    if (!payload.targetDisplayId.empty()) {
                        const auto list = displays();
                        for (const auto& scr : list) {
                            if (scr.id == payload.targetDisplayId || scr.device == payload.targetDisplayId) {
                                config.SetNamedValue(L"Display", str(scr.id));
                                break;
                            }
                        }
                    }
                    saveSettings(config);
                    invalidateSettingsSnapshot();
                    publish(true);
                }
            }
            else if (event.command==L"topEdgeMoveX") {
                if (!invalidSettings && event.revision >= 0.05 && event.revision <= 0.95) {
                    const auto payload = mm_runtime::parseDockCommandPayload(event.id);
                    config.SetNamedValue(L"CenterX", num(event.revision));
                    if (!payload.targetDisplayId.empty()) {
                        const auto list = displays();
                        for (const auto& scr : list) {
                            if (scr.id == payload.targetDisplayId || scr.device == payload.targetDisplayId) {
                                config.SetNamedValue(L"Display", str(scr.id));
                                break;
                            }
                        }
                    }
                    saveSettings(config);
                    invalidateSettingsSnapshot();
                    publish(false);
                }
            }
            else if (event.command==L"sideDockMoveY") {
                if (!invalidSettings) {
                    auto sd = config.GetNamedObject(L"sideDock", Object{});
                    sd.SetNamedValue(L"yRatio", num(std::clamp(event.revision, 0.0, 1.0)));
                    config.SetNamedValue(L"sideDock", sd);
                    saveSettings(config);
                    invalidateSettingsSnapshot();
                    publish(false);
                }
            }
            else if (event.command==L"activateApp") {
                if (!testPipe() && !event.id.empty()) {
                    auto imRes = imAggregator.focusByAppOrId(event.id);
                    if (!imRes.success) activateApplication(event.id);
                }
            }
            else if (event.command==L"favoriteTrack") {
                if (!testPipe()) {
                    if (auto live = server.live.load()) favoriteNeteaseTrack(live->title, live->source, true);
                }
            }
            else if (event.command==L"shelfDragHover") {
                auto en = config.TryLookup(L"FileShelfEnabled");
                if (!en || en.ValueType() != JsonValueType::Boolean || en.GetBoolean()) {
                    const bool entering = (event.id == L"1");
                    if (entering) {
                        if (!shelfDragHover) shelfPrevSelected = selected;
                        shelfDragHover = true;
                        selected = L"shelf:main";
                    } else {
                        shelfDragHover = false;
                        if (fileShelf.items().empty() && selected == L"shelf:main") {
                            selected = shelfPrevSelected.empty() ? L"music" : shelfPrevSelected;
                        }
                    }
                    publish(true);
                    SetEvent(server.wake.value);
                }
            }
            else if (event.command==L"shelfOpen") {
                if (!event.id.empty()) {
                    try {
                        fileShelf.openItem(event.id);
                    } catch (const wchar_t* message) { error = message; }
                      catch (...) {}
                }
            }
            else if (event.command==L"shelfRemove") {
                if (!event.id.empty()) {
                    try {
                        fileShelf.remove(event.id);
                        if (fileShelf.items().empty() && !shelfDragHover && selected == L"shelf:main") {
                            selected = shelfPrevSelected.empty() ? L"music" : shelfPrevSelected;
                        }
                        publish(true);
                        SetEvent(server.wake.value);
                    } catch (const wchar_t* message) { error = message; }
                      catch (...) {}
                }
            }
            else if (event.command==L"shelfClear") {
                try {
                    fileShelf.clear();
                    if (!shelfDragHover && selected == L"shelf:main") {
                        selected = shelfPrevSelected.empty() ? L"music" : shelfPrevSelected;
                    }
                    publish(true);
                    SetEvent(server.wake.value);
                } catch (const wchar_t* message) { error = message; }
                  catch (...) {}
            }
            else if (event.command==L"shelfDrop") {
                auto en = config.TryLookup(L"FileShelfEnabled");
                if (!en || en.ValueType() != JsonValueType::Boolean || en.GetBoolean()) {
                    try {
                        fileShelf.addPath(event.id);
                        shelfDragHover = false;
                        selected = L"shelf:main";
                        publish(true);
                        SetEvent(server.wake.value);
                    } catch (const wchar_t* message) { error = message; }
                      catch (...) {}
                }
            }
            else if (event.command==L"shelfDragCompleted") {
                if (!event.id.empty()) {
                    try {
                        const DWORD dropEffect = (event.revision > 0.0)
                            ? static_cast<DWORD>(event.revision)
                            : static_cast<DWORD>(DROPEFFECT_COPY);
                        if (fileShelf.onDragCompleted({event.id}, dropEffect) > 0) {
                            if (fileShelf.items().empty() && !shelfDragHover && selected == L"shelf:main") {
                                selected = shelfPrevSelected.empty() ? L"music" : shelfPrevSelected;
                            }
                            publish(true);
                            SetEvent(server.wake.value);
                        }
                    } catch (...) {}
                }
            }
            else if (event.command==L"hotkeyWorkflow") {
                if (event.id == L"openClipboard") {
                    auto en = config.TryLookup(L"ClipboardHistoryEnabled");
                    if (en && en.ValueType() == JsonValueType::Boolean && en.GetBoolean() && !clipboardHistory.items().empty()) {
                        selected = L"clipboard:main";
                        enabled = true;
                        publish(true);
                        SetEvent(server.wake.value);
                    }
                } else if (event.id == L"openFileShelf") {
                    auto en = config.TryLookup(L"FileShelfEnabled");
                    if (!en || en.ValueType() != JsonValueType::Boolean || en.GetBoolean()) {
                        selected = L"shelf:main";
                        enabled = true;
                        publish(true);
                        SetEvent(server.wake.value);
                    }
                } else if (event.id == L"approveAiSession" || event.id == L"rejectAiSession") {
                    const std::string actionName = (event.id == L"approveAiSession") ? "approve" : "reject";
                    for (const auto& sess : aiSessions.sessions()) {
                        if (sess.status == ai_session::SessionStatus::WaitingApproval) {
                            auto res = aiSessions.respond(sess.id, actionName, "", 0, sess.pendingToken);
                            if (res.ok) {
                                publish(false);
                                SetEvent(server.wake.value);
                            }
                            break;
                        }
                    }
                } else if (event.id == L"toggleFocusTimer") {
                    try {
                        if (focus.timers.items.Size() > 0) {
                            auto first = focus.timers.items.GetObjectAt(0);
                            Object req;
                            req.SetNamedValue(L"id", str(field(first, L"id")));
                            req.SetNamedValue(L"action", str(first.GetNamedBoolean(L"running", false) ? L"pause" : L"resume"));
                            Object dummyResp;
                            focus.operate(L"timerAction", req, dummyResp);
                            publish(true);
                            SetEvent(server.wake.value);
                        }
                    } catch (...) {}
                } else if (event.id == L"joinActiveMeeting") {
                    auto calCfg = calendarConfigFromJson(config);
                    auto activeCal = calCfg.enabled ? calendarSync.activeCountdown(calCfg, unixNowModel()) : std::nullopt;
                    if (activeCal && !activeCal->meetingUrl.empty()) {
                        openValidatedMeetingUrl(activeCal->meetingUrl, L"hotkey:joinActiveMeeting");
                    }
                } else if (event.id == L"toggleWidgetPeek") {
                    ++widgetPeekPulse;
                    markStateChanged();
                    publish(false);
                    SetEvent(server.wake.value);
                }
            }
            else if (event.command==L"clipboardUpdate") {
                auto en = config.TryLookup(L"ClipboardHistoryEnabled");
                if (en && en.ValueType() == JsonValueType::Boolean && en.GetBoolean() && !testPipe()) {
                    auto res = clipboardHistory.captureFromSystemClipboard(window);
                    if (res.captured) {
                        publish(false);
                        SetEvent(server.wake.value);
                    }
                }
            }
            else if (event.command==L"pluginCardClick") {
                auto separator = event.id.find(L'/');
                if (separator == Text::npos) continue;
                const auto cardKey = event.id.substr(0, separator);
                const auto actionKey = event.id.substr(separator + 1);
                if (cardKey.starts_with(L"usb:")) {
                    auto dispatcher = usb_system::makeWin32UsbDispatcher();
                    usb_system::UsbActionResult usbRes{};
                    if (actionKey.starts_with(L"open:")) {
                        usbRes = dispatcher.openDrive(wideToUtf8Model(actionKey.substr(5)));
                    } else if (actionKey.starts_with(L"eject:")) {
                        usbRes = dispatcher.eject(wideToUtf8Model(actionKey.substr(6)));
                    } else {
                        continue;
                    }
                    extensionFeedback = utf8ToWideModel(usbRes.messageZh.empty()
                        ? (usbRes.ok ? "操作已完成" : "操作失败")
                        : usbRes.messageZh);
                    extensionFeedbackId = cardKey;
                    extensionFeedbackUntil = GetTickCount64() + 3000;
                    if (notice.id == cardKey) {
                        notice.value = usbRes.ok
                            ? (actionKey.starts_with(L"eject:") ? L"已安全弹出" : L"已打开")
                            : L"操作失败";
                        notice.detail = extensionFeedback;
                        noticeUntil = GetTickCount64() + 3200;
                    }
                    publish(false);
                    SetEvent(server.wake.value);
                    continue;
                }
                if (cardKey == L"shelf:main" || cardKey == L"clipboard:main" || cardKey == L"inbox:main") {
                    if (selected != cardKey) continue;
                    try {
                        if (cardKey == L"shelf:main") {
                            if (actionKey == L"clear") fileShelf.clear();
                            else if (actionKey.starts_with(L"open:")) fileShelf.openItem(actionKey.substr(5));
                            else if (actionKey.starts_with(L"reveal:")) fileShelf.revealItem(actionKey.substr(7));
                            else if (actionKey.starts_with(L"drag:")) {
                                auto paths = fileShelf.collectDraggablePaths(actionKey.substr(5));
                                if (!paths.empty()) {
                                    server.pendingShelfDrag.store(std::make_shared<std::vector<std::wstring>>(std::move(paths)));
                                    PostMessageW(window, Settings::shelfDragStart, 0, 0);
                                }
                            }
                        } else if (cardKey == L"clipboard:main") {
                            if (actionKey == L"clear") clipboardHistory.clear(false);
                            else if (actionKey.starts_with(L"copy:")) clipboardHistory.copyBackToSystemClipboard(actionKey.substr(5), window);
                            else if (actionKey.starts_with(L"paste:")) {
                                HWND target = reinterpret_cast<HWND>(server.lastExternalForegroundHwnd.load(std::memory_order_relaxed));
                                auto pasteRes = clipboardHistory.restoreFocusAndPaste(actionKey.substr(6), target, window);
                                extensionFeedback = pasteRes.message.empty() ? (pasteRes.pasted ? L"已自动粘贴" : L"已回写剪贴板") : pasteRes.message;
                            }
                            else if (actionKey.starts_with(L"drag:")) {
                                auto paths = clipboardHistory.collectDraggablePaths(actionKey.substr(5));
                                if (!paths.empty()) {
                                    server.pendingClipboardDrag.store(std::make_shared<std::vector<std::wstring>>(std::move(paths)));
                                    PostMessageW(window, Settings::clipboardDragStart, 0, 0);
                                }
                            }
                            else if (actionKey.starts_with(L"pin:")) clipboardHistory.togglePin(actionKey.substr(4));
                            else if (actionKey.starts_with(L"remove:")) clipboardHistory.remove(actionKey.substr(7));
                            else if (actionKey.starts_with(L"select:")) {
                                const auto selKey = actionKey.substr(7);
                                if (selKey == L"0") clipboardHistory.selectCardIndex(0);
                                else if (selKey == L"1") clipboardHistory.selectCardIndex(1);
                                else if (selKey == L"2") clipboardHistory.selectCardIndex(2);
                                else clipboardHistory.selectCardEntry(selKey);
                            }
                        } else if (cardKey == L"inbox:main") {
                            if (actionKey == L"clear") {
                                const auto sysIds = notificationInbox.collectSystemNotificationIds();
                                notificationInbox.clear();
                                if (!testPipe()) {
                                    for (uint32_t sysId : sysIds) notifications.dismissSystemNotification(sysId);
                                }
                            } else if (actionKey == L"markAllRead") {
                                notificationInbox.markAllRead();
                            } else if (actionKey == L"refresh") {
                                notifications.refreshAccessNow();
                                if (!testPipe() && config.GetNamedBoolean(L"NotificationsEnabled", true)) {
                                    notifications.poll(config, GetTickCount64());
                                }
                                notificationInbox.syncFromNotifications(notifications);
                            } else if (actionKey == L"openSettings") {
                                launch_security::LaunchTargetPolicy settingsPolicy{};
                                settingsPolicy.allowHttps = false;
                                settingsPolicy.allowLocalPath = false;
                                settingsPolicy.allowControlledMsSettings = true;
                                constexpr std::wstring_view kNotificationSettingsUri = L"ms-settings:notifications";
                                const auto checked = launch_security::ValidateLaunchTarget(kNotificationSettingsUri, settingsPolicy);
                                require(checked.ok, L"系统通知设置目标未通过安全校验");
                                if (!testPipe()) {
                                    ShellExecuteW(window, L"open", L"ms-settings:notifications", nullptr, nullptr, SW_SHOWNORMAL);
                                }
                            } else if (actionKey.starts_with(L"markRead:")) {
                                notificationInbox.markRead(actionKey.substr(9), true);
                            } else if (actionKey.starts_with(L"copyCode:")) {
                                notificationInbox.invokeAction(actionKey.substr(9), L"copyCode", window, !testPipe());
                            } else if (actionKey.starts_with(L"muteApp:")) {
                                const auto itemId = actionKey.substr(8);
                                Object mutePayload;
                                mutePayload.SetNamedValue(L"id", str(itemId));
                                mutePayload.SetNamedValue(L"action", str(L"muteApp"));
                                Object muteResp;
                                dispatch(L"inboxAction", mutePayload, muteResp);
                            } else if (actionKey.starts_with(L"remove:")) {
                                const auto itemId = actionKey.substr(7);
                                const uint32_t sysId = notificationInbox.findSystemNotificationId(itemId);
                                notificationInbox.remove(itemId);
                                if (sysId != 0 && !testPipe()) {
                                    notifications.dismissSystemNotification(sysId);
                                }
                            }
                        }
                        extensionFeedback = L"操作已完成";
                    } catch (const wchar_t* message) { extensionFeedback = message; }
                      catch (...) { extensionFeedback = L"操作失败"; }
                    extensionFeedbackId = cardKey;
                    extensionFeedbackUntil = GetTickCount64()+2600;
                    publish(false);
                    SetEvent(server.wake.value);
                    continue;
                }
                if (selected != L"plugin:"+cardKey) continue;
                value.SetNamedValue(L"pluginId",str(cardKey));
                value.SetNamedValue(L"surface",str(L"island"));
                value.SetNamedValue(L"actionId",str(actionKey));
                try {
                    dispatch(L"pluginActionInvoke",value,response);
                    extensionFeedback = L"操作已提交";
                } catch (const wchar_t* message) { extensionFeedback = message; }
                  catch (...) { extensionFeedback = L"插件操作失败"; }
                extensionFeedbackId = L"plugin:" + cardKey;
                extensionFeedbackUntil = GetTickCount64()+2600;
                publish(false);
                SetEvent(server.wake.value);
            }
            else if (event.command==L"islandCycle") dispatch(event.command,num(event.revision),response);
            else if (event.command==L"stripExpand") {
                // 常驻长条按格展开：只有带详情卡片的微件（待办提醒 / AI 额度环）会响应；
                // 其余微件仅作展示，不展开也不劫持当前活动。
                Text target;
                if (event.id == L"todo") target = L"todos";
                else if (event.id == L"ai_quota") target = L"quota";
                if (target.empty() || std::ranges::find(components,target)==components.end()) continue;
                selected = target;
                enabled = true;
                server.tier = 2;
                publish(false);
                SetEvent(server.wake.value);
            }
            else if (event.command==L"aiSessionAction") {
                const std::string payloadUtf8 = winrt::to_string(event.id);
                std::optional<ai_session::AiSession> foundSess;
                if (const auto sep = payloadUtf8.rfind('/'); sep != std::string::npos && sep > 0) {
                    foundSess = aiSessions.findSession(payloadUtf8.substr(0, sep));
                }
                const auto route = ai_session::routing::parseAiSessionActionPayload(
                    payloadUtf8, foundSess ? &*foundSess : nullptr);
                if (route.kind == ai_session::routing::ParsedActionRoute::Kind::Invalid) {
                    if (!route.sessionId.empty()) {
                        extensionFeedbackId = L"ai_session:" + Text(winrt::to_hstring(route.sessionId));
                        extensionFeedback = route.errorMessage.empty()
                                                ? L"会话操作无效"
                                                : Text(winrt::to_hstring(route.errorMessage));
                        extensionFeedbackUntil = GetTickCount64() + 2600;
                        publish(false);
                        SetEvent(server.wake.value);
                    }
                    continue;
                }
                const Text sid = Text(winrt::to_hstring(route.sessionId));
                auto publishFallbackIfFailed = [&](const Text& targetSid, const wchar_t* defaultMsg) {
                    if (auto okVal = response.TryLookup(L"success");
                        okVal && okVal.ValueType() == JsonValueType::Boolean && !okVal.GetBoolean()) {
                        const Text expectedId = L"ai_session:" + targetSid;
                        const Text msg = field(response, L"message");
                        if (extensionFeedbackId != expectedId || extensionFeedback.empty()) {
                            extensionFeedbackId = expectedId;
                            extensionFeedback = msg.empty() ? Text(defaultMsg) : msg;
                            extensionFeedbackUntil = GetTickCount64() + 2600;
                            publish(false);
                            SetEvent(server.wake.value);
                        }
                    }
                };
                if (route.kind == ai_session::routing::ParsedActionRoute::Kind::Focus) {
                    value.SetNamedValue(L"sessionId", str(sid));
                    try {
                        dispatch(L"aiSessionFocus", value, response);
                        publishFallbackIfFailed(sid, L"目标窗口已关闭或无法跳转");
                    } catch (const wchar_t* message) {
                        extensionFeedbackId = L"ai_session:" + sid;
                        extensionFeedback = message;
                        extensionFeedbackUntil = GetTickCount64() + 2600;
                        publish(false);
                        SetEvent(server.wake.value);
                    } catch (...) {
                        extensionFeedbackId = L"ai_session:" + sid;
                        extensionFeedback = L"目标窗口已关闭或无法跳转";
                        extensionFeedbackUntil = GetTickCount64() + 2600;
                        publish(false);
                        SetEvent(server.wake.value);
                    }
                } else {
                    value.SetNamedValue(L"sessionId", str(sid));
                    if (!route.pendingToken.empty()) {
                        value.SetNamedValue(L"pendingToken", str(Text(winrt::to_hstring(route.pendingToken))));
                    }
                    value.SetNamedValue(L"action", str(Text(winrt::to_hstring(route.action))));
                    if (!route.reply.empty()) {
                        value.SetNamedValue(L"reply", str(Text(winrt::to_hstring(route.reply))));
                    }
                    try {
                        dispatch(L"aiSessionRespond", value, response);
                        publishFallbackIfFailed(sid, L"审批操作失败（会话可能已过期或超时）");
                    } catch (const wchar_t* message) {
                        extensionFeedbackId = L"ai_session:" + sid;
                        extensionFeedback = message;
                        extensionFeedbackUntil = GetTickCount64() + 2600;
                        publish(false);
                        SetEvent(server.wake.value);
                    } catch (...) {
                        extensionFeedbackId = L"ai_session:" + sid;
                        extensionFeedback = L"审批操作失败（会话可能已过期或超时）";
                        extensionFeedbackUntil = GetTickCount64() + 2600;
                        publish(false);
                        SetEvent(server.wake.value);
                    }
                }
            }
            else if (event.command==L"aiSessionFocus") {
                if (!event.id.empty()) {
                    value.SetNamedValue(L"sessionId", str(event.id));
                    try {
                        dispatch(L"aiSessionFocus", value, response);
                        if (auto okVal = response.TryLookup(L"success");
                            okVal && okVal.ValueType() == JsonValueType::Boolean && !okVal.GetBoolean()) {
                            const Text expectedId = L"ai_session:" + event.id;
                            const Text msg = field(response, L"message");
                            if (extensionFeedbackId != expectedId || extensionFeedback.empty()) {
                                extensionFeedbackId = expectedId;
                                extensionFeedback = msg.empty() ? Text(L"目标窗口已关闭或无法跳转") : msg;
                                extensionFeedbackUntil = GetTickCount64() + 2600;
                                publish(false);
                                SetEvent(server.wake.value);
                            }
                        }
                    } catch (const wchar_t* message) {
                        extensionFeedbackId = L"ai_session:" + event.id;
                        extensionFeedback = message;
                        extensionFeedbackUntil = GetTickCount64() + 2600;
                        publish(false);
                        SetEvent(server.wake.value);
                    } catch (...) {
                        extensionFeedbackId = L"ai_session:" + event.id;
                        extensionFeedback = L"目标窗口已关闭或无法跳转";
                        extensionFeedbackUntil = GetTickCount64() + 2600;
                        publish(false);
                        SetEvent(server.wake.value);
                    }
                }
            }
            else if (event.command==L"apiDisplayChoice") {
                auto separator = event.id.rfind(L'/');
                if (separator == Text::npos || separator == 0) continue;
                auto suffix = View(event.id).substr(separator+1);
                if (suffix.size() != 1 || suffix[0] < L'0' || suffix[0] > L'3') continue;
                value.SetNamedValue(L"id",str(event.id.substr(0,separator)));
                value.SetNamedValue(L"index",num(static_cast<double>(suffix[0]-L'0')));
                try {
                    dispatch(L"apiDisplayChoice",value,response);
                    extensionFeedback = L"已选择：" + field(response,L"option");
                } catch (const wchar_t* message) { extensionFeedback = message; }
                  catch (...) { extensionFeedback = L"选项操作失败"; }
                extensionFeedbackId = L"api:" + event.id.substr(0,separator);
                extensionFeedbackUntil = GetTickCount64()+2600;
                publish(false);
                SetEvent(server.wake.value);
            }
            else if (event.command==L"apiDisplayOpen") {
                if (!testPipe()) {
                    auto link = extensions.displayLink(event.id);
                    if (!link.empty()) {
                        launch_security::LaunchTargetPolicy apiPolicy{};
                        apiPolicy.allowHttps = true;
                        apiPolicy.allowMailto = true;
                        apiPolicy.allowLocalPath = true;
                        apiPolicy.blockDangerousExtensions = true;
                        const auto check = launch_security::ValidateLaunchTarget(std::wstring_view(link), apiPolicy);
                        if (!check.ok) {
                            recordRuntimeError(diagnostics::ErrorCategory::Ipc, "LAUNCH_TARGET_BLOCKED",
                                               check.errorWide, L"apiDisplayOpen");
                            extensionFeedbackId = L"api:" + event.id;
                            extensionFeedback = check.errorWide;
                            extensionFeedbackUntil = GetTickCount64() + 2600;
                            publish(false);
                            SetEvent(server.wake.value);
                        } else {
                            const auto execRes = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", link.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
                            if (execRes <= 32) {
                                recordRuntimeError(diagnostics::ErrorCategory::Ipc, "LAUNCH_EXECUTE_FAILED",
                                                   L"ShellExecuteW 打开展示链接失败", L"apiDisplayOpen");
                                extensionFeedbackId = L"api:" + event.id;
                                extensionFeedback = L"无法打开展示链接";
                                extensionFeedbackUntil = GetTickCount64() + 2600;
                                publish(false);
                                SetEvent(server.wake.value);
                            }
                        }
                    }
                }
            }
            else if (event.command==L"closeTodoIsland") {
                value.SetNamedValue(L"key",str(L"TodoIslandEnabled"));
                value.SetNamedValue(L"value",flag(false));
                dispatch(L"update",value,response);
            }
            else if (event.command==L"translation") {
                value.SetNamedValue(L"key",str(L"Translation"));
                value.SetNamedValue(L"value",flag(!config.GetNamedBoolean(L"Translation")));
                dispatch(L"update",value,response);
            }
            else if (event.command==L"musicCardMode") {
                const auto modeStr = event.id.empty()
                    ? Text(musicCardModeKey(nextMusicCardMode(parseMusicCardMode(field(config, L"MusicCardMode", L"Split")))))
                    : event.id;
                value.SetNamedValue(L"key",str(L"MusicCardMode"));
                value.SetNamedValue(L"value",str(modeStr));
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
        } catch (const wchar_t* message) {
            recordRuntimeError(diagnostics::ErrorCategory::Ipc, "DISPATCH_ERROR",
                               message ? View(message) : View(L"操作失败"), event.command);
        } catch (...) {
            recordRuntimeError(diagnostics::ErrorCategory::Ipc, "DISPATCH_ERROR",
                               L"操作失败", event.command);
        }
    }
}

void Model::flush() {
    // 周期性持久化检查点（30s tick / 配置备份前刷盘）：仅落盘活动数据，不拆毁 IM Worker 或阻塞 IPC 主循环。
    if (dirtyTimers && focus.timers.error.empty()) {
        focus.timers.commit(focus.timers.items);
        dirtyTimers = false;
    }
    stats.flush();
    automation.flush();
}

void Model::shutdown() {
    flush();
    updater.shutdown();
    calendarSync.stop();
    quotaMonitor.stop();
    aiSessions.stopHookServer();
    aiSessions.stopBackground();
    imAggregator.stopWorker();
    stopAsyncWorkers();
}

DWORD Model::delay() const {
    telemetry::DelayContext ctx{};
    ctx.visibility.enabled = enabled;
    ctx.visibility.manualHidden = server.manual;
    ctx.visibility.locked = server.locked;
    ctx.visibility.fullscreen = server.fullscreenSuppressed;
    ctx.visibility.desktopConsumersActive = desktopGpu || desktopNet || desktopDisk || desktopAudio;
    ctx.soundsActive = sounds.active();
    ctx.timerRunning = running;
    ctx.noticeActive = noticeUntil != 0;
    // Notifications::delay 内部即 computeNotificationDelayMs(pending, standby)：pending 时恒为 50ms，
    // 非 pending 时 >= 1000ms；以非待机参数探测 pending 后交由 computeModelDelayMs 统一计算一次
    ctx.pendingNotificationListener = notifications.delay(false) < telemetry::kDefaultIdleDelayMs;
    const auto delayMs = static_cast<DWORD>(telemetry::computeModelDelayMs(ctx));
    return workbenchVisible ? std::min<DWORD>(delayMs,1000) : delayMs;
}

void Model::tick() {
    auto tickTime = GetTickCount64();
    if (workbenchVisible && (!workbenchEnabled() || !enabled || server.manual || server.locked || server.fullscreenSuppressed)) setWorkbenchVisible(false);
    requestWorkbenchSample(tickTime);
    const bool asyncChanged = drainAsyncResults();
    bool feedbackExpired = extensionFeedbackUntil && tickTime >= extensionFeedbackUntil;
    if (feedbackExpired) extensionFeedbackUntil = 0;
    const bool pluginCardsChanged = pluginCards.refresh(tickTime);
    if (pluginCardsChanged) {
        cachedPluginCards = nullptr;
        cacheTracker.markDirty(ipc_cache::SnapshotDomain::PluginCards);
    }
    if (extensions.refresh(tickTime) || pluginCardsChanged || feedbackExpired) {
        publish(false);
        SetEvent(server.wake.value);
    }
    const bool aiStandby = server.locked || server.fullscreenSuppressed || server.manual || !enabled;
    aiSessions.setSuspended(aiStandby);
    if (aiSessionsDirty.exchange(false, std::memory_order_relaxed)) {
        publish(false);
        SetEvent(server.wake.value);
    }
    if (fileShelf.ttlHours() > 0 && !fileShelf.items().empty() && tickTime >= nextShelfPruneTick) {
        nextShelfPruneTick = tickTime + 60'000;
        try {
            if (fileShelf.pruneExpired() > 0) {
                if (fileShelf.items().empty() && !shelfDragHover && selected == L"shelf:main") {
                    selected = shelfPrevSelected.empty() ? L"music" : shelfPrevSelected;
                }
                publish(false);
                SetEvent(server.wake.value);
            }
        } catch (...) {}
    }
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
    if (minute) cacheTracker.markDirty(ipc_cache::SnapshotDomain::Todos);
    if (running) cacheTracker.markDirty(ipc_cache::SnapshotDomain::Timers);
    bool changed = phase || asyncChanged;
    ULONGLONG awake{};
    QueryUnbiasedInterruptTime(&awake);
    awake /= 10000;
    stats.sample(tasks.today,elapsed,awake,server.locked,focused);
    bool production = server.media && !testPipe();
    if (production && updateScheduler.shouldTrigger(now, config.GetNamedBoolean(L"AutoCheckUpdatesEnabled", true), updater.busy())) {
        updateScheduler.markChecked(now);
        updater.checkAsync(field(config,L"UpdateChannel",L"stable"),field(config,L"UpdateSource",L"gitcode"));
    }
    if (weather.poll(now,production)) changed = true;
    for (auto& [city,source] : otherCities) if (source.poll(now,production)) changed = true;
    {
        // 监听后台 AI 额度监控快照版本，一旦采集完成立即同步控制中心与灵动岛状态
        const uint64_t qRev = quotaMonitor.snapshotRevision();
        if (qRev != lastQuotaRev) {
            lastQuotaRev = qRev;
            changed = true;
            markStateChanged();
        }
        // 每 500ms 轻量探测前台窗口，对全量进程快照（CreateToolhelp32Snapshot）按待机/冷却/5s 周期节流门控
        if (production && now >= nextAgentPoll) {
            nextAgentPoll = now + 500;
            const bool agentStandby = server.locked || server.fullscreenSuppressed || !enabled || server.manual;
            Text nextFg = agentStandby ? foregroundAgent : probeForegroundAgent();
            const bool fgChanged = (nextFg != foregroundAgent);
            const bool takeSnap = telemetry::shouldTakeAgentProcessSnapshot(
                now, lastAgentSnapshotMs, fgChanged, agentStandby);
            std::vector<Text> nextRunning = runningAgents;
            if (takeSnap) {
                probeActiveAgents(nextFg, nextRunning, true);
                lastAgentSnapshotMs = now;
            } else if (!nextFg.empty() && std::ranges::find(nextRunning, nextFg) == nextRunning.end()) {
                nextRunning.push_back(nextFg);
                std::sort(nextRunning.begin(), nextRunning.end());
            }
            if (nextFg != foregroundAgent || nextRunning != runningAgents) {
                foregroundAgent = std::move(nextFg);
                runningAgents = std::move(nextRunning);
                changed = true;
            }
        }
    }
    {
        auto calCfg = calendarConfigFromJson(config);
        const int64_t nowUnix = unixNowModel();
        // 零主线程磁盘 IO：仅在无锁周期到期时才构造源列表并唤醒后台线程
        if (production && calendarSync.shouldPoll(calCfg, nowUnix)) {
            calendarSync.triggerRefresh(calCfg, calendarSourcesFromJson(config, directory, false), directory, false);
        }
        if (now - lastCalendarTick >= 1000) {
            lastCalendarTick = now;
            bool nowActive = calCfg.enabled && calendarSync.activeCountdown(calCfg, nowUnix).has_value();
            if (nowActive || hasActiveCalendar) {
                changed = true;
            }
            if (calCfg.enabled) {
                const auto dueMeetings = calendarReminderEngine.evaluate(calendarSync.eventsSnapshot(), nowUnix, calCfg.leadMinutes);
                for (const auto& m : dueMeetings) {
                    Activity card;
                    card.card = Card::notice;
                    card.id = utf8ToWideModel(m.dedupeKey);
                    card.title = m.summary.empty() ? Text(L"即将开始会议") : utf8ToWideModel(m.summary);
                    const int64_t mins = std::max<int64_t>(1, (m.remainingSec + 59) / 60);
                    Text detail = std::to_wstring(mins) + L" 分钟后开始";
                    if (!m.location.empty()) {
                        detail += L" · " + utf8ToWideModel(m.location);
                    } else if (!m.sourceName.empty()) {
                        detail += L" · " + utf8ToWideModel(m.sourceName);
                    }
                    card.detail = std::move(detail);
                    card.value = tasks.now;
                    pendingCalendarReminders.enqueue(m.dedupeKey, m.startSec, m.endSec, std::move(card), nowUnix);
                }
            }
        }
    }
    // 按需硬件遥测采样：锁屏期间跳过桌面指标与无线电量轮询；岛内遥测按真实可见性（含全屏抑制）门控
    telemetry::VisibilityState telemetryVis{};
    telemetryVis.enabled = enabled;
    telemetryVis.manualHidden = server.manual;
    telemetryVis.locked = server.locked;
    telemetryVis.fullscreen = server.fullscreenSuppressed;
    telemetryVis.desktopConsumersActive = desktopGpu || desktopNet || desktopDisk || desktopAudio;
    telemetryVis.production = production;
    telemetry::FeatureFlags telemetryFlags{};
    telemetryFlags.wantIslandMetrics = config.GetNamedBoolean(L"IslandResidentShowSystem") || config.GetNamedBoolean(L"IslandKeepVisibleEnabled");
    telemetryFlags.desktopGpu = desktopGpu;
    telemetryFlags.desktopNet = desktopNet;
    telemetryFlags.desktopDisk = desktopDisk;
    telemetryFlags.desktopAudio = desktopAudio;
    telemetryFlags.desktopBattery = desktopBattery;
    telemetryFlags.showResidentDevices = config.GetNamedBoolean(L"IslandResidentShowDevices");
    telemetryFlags.deviceRemindersEnabled = config.GetNamedBoolean(L"DeviceRemindersEnabled");
    telemetryFlags.showDevicesOrReminders = telemetryFlags.showResidentDevices;
    if (telemetryVis.islandVisible() && config.HasKey(L"persistent") && config.Lookup(L"persistent").ValueType() == JsonValueType::Object) {
        auto po = config.GetNamedObject(L"persistent");
        if (field(po, L"mode", L"active_only") != L"active_only") {
            telemetryFlags.wantIslandMetrics = true;
            if (po.HasKey(L"widgets") && po.Lookup(L"widgets").ValueType() == JsonValueType::Array) {
                auto warr = po.GetNamedArray(L"widgets");
                for (uint32_t i = 0; i < warr.Size(); ++i) {
                    if (warr.GetAt(i).ValueType() != JsonValueType::Object) continue;
                    auto wi = warr.GetObjectAt(i);
                    if (!wi.GetNamedBoolean(L"enabled", false)) continue;
                    auto wid = field(wi, L"id");
                    if (wid == L"gpu") telemetryFlags.wantIslandGpu = true;
                    else if (wid == L"network") telemetryFlags.wantIslandNet = true;
                    else if (wid == L"disk") telemetryFlags.wantIslandDisk = true;
                    else if (wid == L"mic") telemetryFlags.wantIslandMic = true;
                }
            }
        }
    }
    const auto tickProbe = telemetry::evaluateProbes(telemetryVis, telemetryFlags);
    const bool wantVolumeTick = desktopAudio && tickProbe.sampleSnapshotVolume && now >= nextVolume;
    if (wantVolumeTick) {
        nextVolume = now + 1000;
    }
    if (tickProbe.sampleTickMetrics || wantVolumeTick || workbenchVisible) {
        requestMetricsAsync(now, tickProbe.collectGpu, tickProbe.collectNet, tickProbe.collectDisk, tickProbe.collectMic, wantVolumeTick);
    }
    if (tickProbe.sampleDesktopBattery && now >= nextBattery) {
        requestBatteriesAsync(now);
        nextBattery = now + 30000;
    }
    if (selected == L"resident" && now >= residentSwitchAt) {
        ++residentSlot;
        residentSwitchAt = now + 5000;
        changed = true;
    }
    if (practice.active && (server.locked || now >= practice.until)) {
        stopPractice();
    }
    if (now>=nextPrune) {
        notifications.prune(static_cast<unsigned>(std::clamp(config.GetNamedNumber(L"NotificationHistoryDays"),1.,30.)));
        nextPrune = now+3600000;
    }
    if (allow && production && config.GetNamedBoolean(L"NotificationsEnabled")) notifications.poll(config,now);
    else notifications.stop();
    notificationInbox.syncFromNotifications(notifications);
    devices.poll(window,config,allow && production,now);
    if (!transitions.empty()) {
        pendingTimerTransitions.enqueueBatch(transitions);
        // 全屏抑制期间（非锁屏）立即播放计时器提示音，待退出全屏/通知空闲后再补发阶段切换提示，避免静音无感错过
        if (!allow && !server.locked && (server.media || testPipe())) {
            try {
                if (sounds.play(config, L"Timer", testPipe()) && testPipe()) ++mutedCues;
            } catch (...) {
                error = L"提示音播放失败";
            }
        }
    }
    {
        std::wstring_view preferredTimerId;
        if (selected.starts_with(L"timer:")) {
            preferredTimerId = std::wstring_view(selected).substr(6);
        }
        Activity readyTimerCard;
        if (pendingTimerTransitions.popReady(allow, noticeUntil != 0, preferredTimerId, readyTimerCard)) {
            selected = L"timer:" + readyTimerCard.id;
            track(L"timer", readyTimerCard);
            changed = true;
        }
    }
    if (allow && !phase && !noticeUntil && !pendingCalendarReminders.empty()) {
        Activity nextCalNotice;
        if (pendingCalendarReminders.popNextValid(unixNowModel(), nextCalNotice)) {
            notice = std::move(nextCalNotice);
            noticeKind = L"calendar";
            noticeUntil = now + 6500;
            track(L"calendar", notice);
            changed = true;
        }
    }
    if (minute && tasks.today!=automation.date) {
        automation.date = tasks.today;
        automation.usage.Clear();
        ++automation.usageRevision;
        automation.dirty = true;
        automation.stop();
        cacheTracker.markDirty(ipc_cache::SnapshotDomain::Rules);
    }
    if (!allow) automation.alerts.clear();
    try {
        if (production && !server.locked) automation.poll(tasks,awake,config.GetNamedBoolean(L"AppEntryRemindersEnabled"),config.GetNamedBoolean(L"AppUsageRemindersEnabled"),allow);
        else if (automation.monitoring) automation.stop();
    } catch (...) {
        recordRuntimeError(diagnostics::ErrorCategory::Storage, "APP_RULE_SAVE_FAILED", L"应用提醒写入失败", L"tick");
    }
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
        notice.value = notification_lifecycle::prepareDequeuedNoticeValue(notice.value, tasks.now);
        noticeKind = L"notice";
        noticeUntil = now + notification_lifecycle::noticeDisplayDurationMs(notice.value);
        track(L"notice",notice);
        changed = true;
    }
    while (!notifications.activatedImPlatforms.empty()) {
        auto plat = notifications.activatedImPlatforms.front();
        notifications.activatedImPlatforms.pop_front();
        if (imAggregator.markPlatformRead(plat) > 0) {
            changed = true;
        }
        if (noticeKind == L"notice" && noticeUntil) {
            const std::wstring prefix = L"im:" + std::wstring(im::platformKey(plat)) + L":";
            if (notice.id.starts_with(prefix)) {
                noticeUntil = 0;
                noticeKind.clear();
                changed = true;
            }
        }
    }
    const bool imLocked = server.locked.load();
    const bool imFullscreenSuppressed = server.fullscreenSuppressed.load();
    const bool imDisplaySuppressed = imLocked || imFullscreenSuppressed;
    imAggregator.setDisplaySuppressed(imLocked, imFullscreenSuppressed);
    while (!notifications.imSignals.empty()) {
        auto ev = std::move(notifications.imSignals.front());
        notifications.imSignals.pop_front();
        auto ing = imAggregator.ingest(ev);
        if (ing.shouldProbeUia && production && !imDisplaySuppressed) {
            imAggregator.requestUiaProbeAsync(ing.conversationId, static_cast<int64_t>(now));
        }
        if (ing.shouldPopup && allow && !phase && !noticeUntil) {
            if (auto conv = imAggregator.findConversation(ing.conversationId)) {
                Activity card;
                card.card = Card::notice;
                card.id = conv->id;
                card.title = (conv->sender.empty() || conv->sender == conv->platformName)
                    ? conv->platformName
                    : (conv->platformName + L" · " + conv->sender);
                card.detail = !conv->body.empty()
                    ? conv->body
                    : (conv->unreadCount > 1 ? (L"有 " + std::to_wstring(conv->unreadCount) + L" 条未读消息") : L"收到新消息");
                card.value = tasks.now;
                notice = std::move(card);
                noticeKind = L"notice";
                noticeUntil = now + 5000;
                // 隐私保护：IM 聊天正文严禁落盘 history.json（allowRecord = false）
                track(L"notice", notice, false);
                changed = true;
            }
        }
    }
    if (production && !imDisplaySuppressed) {
        imAggregator.pollActiveWindows(static_cast<int64_t>(now));
    }
    if (auto uiaUpdated = imAggregator.pollUiaUpdates(); !uiaUpdated.empty()) {
        for (const auto& cid : uiaUpdated) {
            if (noticeKind == L"notice" && notice.id == cid) {
                if (auto conv = imAggregator.findConversation(cid); conv && !conv->body.empty()) {
                    notice.title = (conv->sender.empty() || conv->sender == conv->platformName)
                        ? conv->platformName
                        : (conv->platformName + L" · " + conv->sender);
                    notice.detail = conv->body;
                }
            } else if (allow && !phase && !noticeUntil) {
                if (auto conv = imAggregator.findConversation(cid); conv) {
                    Activity card;
                    card.card = Card::notice;
                    card.id = conv->id;
                    card.title = (conv->sender.empty() || conv->sender == conv->platformName)
                        ? conv->platformName
                        : (conv->platformName + L" · " + conv->sender);
                    card.detail = !conv->body.empty()
                        ? conv->body
                        : (conv->unreadCount > 1 ? (L"有 " + std::to_wstring(conv->unreadCount) + L" 条未读消息") : L"收到新消息");
                    card.value = tasks.now;
                    notice = std::move(card);
                    noticeKind = L"notice";
                    noticeUntil = now + 5000;
                    track(L"notice", notice, false);
                }
            }
        }
        changed = true;
    }
    telemetryVis.enabled = enabled;
    telemetryFlags.osdEnabled = server.osdEnabled;
    telemetryFlags.micHintEnabled = config.GetNamedBoolean(L"MicrophoneMuteHintEnabled", true);
    telemetryFlags.touchpadHintEnabled = config.GetNamedBoolean(L"TouchpadHintEnabled", true);
    const auto osdProbe = telemetry::evaluateProbes(telemetryVis, telemetryFlags);
    auto hint = system.poll(osdProbe.pollOsd, osdProbe.pollOsdMic, osdProbe.pollOsdTouchpad);
    if (!hint.empty()) {
        const bool isMic = (hint == L"mic" || hint == L"micMuted" || hint == L"micLive");
        notice = Activity{};
        notice.card = Card::notice;
        notice.title = isMic ? L"麦克风" : L"触控板";
        notice.running = isMic ? system.microphone.value_or(false) : system.touchpad.value_or(false);
        notice.value = isMic ? (notice.running ? L"已静音" : L"未静音") : (notice.running ? L"已开启" : L"已关闭");
        notice.detail = L"系统状态";
        noticeKind = L"osdPreview";
        noticeUntil = now+2500;
        changed = true;
    }
    if (phase || now-checkpoint>=30000) {
        checkpoint = now;
        try { flush(); } catch (...) {
            recordRuntimeError(diagnostics::ErrorCategory::Storage, "ACTIVITY_FLUSH_FAILED", L"活动数据写入失败", L"tick");
        }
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
        } catch (...) {
            recordRuntimeError(diagnostics::ErrorCategory::Storage, "TODO_SAVE_FAILED", L"待办提醒写入失败", L"tick");
        }
    }
    // 任务栏/侧边模式低频空闲轮询（1.5s 采样系统性能，10s 采样蓝牙电量，指标与电量计时器独立，受岛可见性门控）
    {
        auto dm = field(config, L"dockMode", config.GetNamedBoolean(L"TaskbarModeEnabled") ? L"Taskbar" : L"Top");
        telemetryVis.enabled = enabled;
        telemetryVis.dockMode = (dm == L"Taskbar") ? telemetry::DockMode::Taskbar
            : (dm == L"Side") ? telemetry::DockMode::Side
            : telemetry::DockMode::Top;
        const auto dockProbe = telemetry::evaluateProbes(telemetryVis, telemetryFlags);
        if (dockProbe.sampleDockIdleMetrics && now >= nextIdlePoll) {
            nextIdlePoll = now + 1500;
            requestMetricsAsync(now, false, true, false, false, false);
        }
        if (dockProbe.sampleDockIdleBattery && now >= nextDockBattery) {
            nextDockBattery = now + 10000;
            requestBatteriesAsync(now);
        }
    }
    if (changed || minute || (noticeUntil && now>=noticeUntil) || (running && now-lastPaint>=1000)) {
        lastPaint = now;
        publish(changed);
        if (running || phase) SetEvent(server.wake.value);
    }
}

void Model::refreshDesktopWidgetError() {
    desktopWidgetError.clear();
    const bool widgetsOn = config.GetNamedBoolean(L"WidgetSystemEnabled", true);
    auto list = config.GetNamedArray(L"DesktopWidgets", Array{});
    if (!widgetsOn) return;
    bool hasWeather = false;
    for (auto entry : list) {
        if (entry.ValueType() != JsonValueType::Object) {
            desktopWidgetError = L"桌面组件配置无效";
            return;
        }
        auto item = entry.GetObject();
        if (field(item, L"id").empty() || field(item, L"kind").empty()) {
            desktopWidgetError = L"桌面组件缺少标识或类型";
            return;
        }
        const auto kind = field(item, L"kind");
        if (kind == L"weather" || kind == L"daylight") hasWeather = true;
    }
    if (!list.Size()) return;
    if (!desktopDllCache.hasValue() || !desktopDllCache.value()) {
        desktopWidgetError = L"缺少桌面组件渲染模块 dotisle_desktop.dll";
        return;
    }
    if (hasWeather) {
        auto reading = weather.snapshot();
        if (reading) {
            auto err = reading.TryLookup(L"error");
            if (err && err.ValueType() == JsonValueType::String && !err.GetString().empty()) {
                desktopWidgetError = err.GetString();
            }
        }
    }
}

void Model::initializeModules() {
    const Path appDir = currentModuleAppDir();
    moduleManager.refresh(appDir, directory);
    std::string errorZh;
    std::string probe;
    moduleReady = module_mgmt::loadAndHealthCheckModules(appDir, errorZh, probe);
    moduleErrors = moduleReady ? Text{} : Text(winrt::to_hstring(errorZh).c_str());
    focusProbeSuffix = probe.empty() ? Text{} : Text(winrt::to_hstring(probe).c_str());
    if (!directory.empty()) {
        const auto pending = module_mgmt::ModuleManager::pendingApplyPath(directory);
        std::error_code ec;
        if (std::filesystem::is_regular_file(pending, ec)) {
            if (!moduleReady) {
                moduleManager.completeStartup(appDir, directory, false, errorZh);
                // Restore already copied by completeStartup; relaunch so the old module loads cleanly.
                wchar_t exePath[32768]{};
                GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
                std::wstring cmd = L"\"";
                cmd += exePath;
                cmd += L"\"";
                int argc = 0;
                std::unique_ptr<LPWSTR, decltype(&LocalFree)> argv(CommandLineToArgvW(GetCommandLineW(), &argc), LocalFree);
                for (int i = 1; argv && i < argc; ++i) {
                    cmd += L" ";
                    cmd += L"\"";
                    cmd += argv.get()[i];
                    cmd += L"\"";
                }
                STARTUPINFOW startup{sizeof(startup)};
                PROCESS_INFORMATION info{};
                if (CreateProcessW(exePath, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                                   Path(exePath).parent_path().c_str(), &startup, &info)) {
                    CloseHandle(info.hThread);
                    CloseHandle(info.hProcess);
                }
                ExitProcess(1);
            }
            moduleManager.completeStartup(appDir, directory, true, {});
            moduleManager.refresh(appDir, directory);
        }
    }
}

bool Model::launchModuleApplyHelper(DWORD callerSettingsPid) {
    if (directory.empty()) return false;
    wchar_t exePath[32768]{};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
    if (!len || len >= ARRAYSIZE(exePath)) return false;
    int argc = 0;
    std::unique_ptr<LPWSTR, decltype(&LocalFree)> argv(CommandLineToArgvW(GetCommandLineW(), &argc), LocalFree);
    std::wstring forwarded;
    for (int i = 1; argv && i < argc; ++i) {
        if (!forwarded.empty()) forwarded += L" ";
        forwarded += L"\"";
        forwarded += argv.get()[i];
        forwarded += L"\"";
    }
    const auto pending = module_mgmt::ModuleManager::readPendingApply(directory);
    const auto stagedPathOpt = module_mgmt::ModuleManager::pathFromUtf8(pending.staged);
    if (!stagedPathOpt.has_value() || stagedPathOpt->empty()) return false;
    module_mgmt::ModuleManager::writePendingApply(
        directory, currentModuleAppDir(), pending.id, pending.fileName, *stagedPathOpt,
        pending.rollback, pending.rollbackFailed,
        wideToUtf8Model(exePath), wideToUtf8Model(forwarded),
        wideToUtf8Model(Path(exePath).parent_path().wstring()));
    std::wstring helper = module_mgmt::buildModuleApplyHelperArgs(
        exePath, static_cast<uint32_t>(GetCurrentProcessId()),
        static_cast<uint32_t>(callerSettingsPid), directory.wstring());
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION info{};
    std::wstring mutableCmd = helper;
    if (!CreateProcessW(exePath, mutableCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, nullptr,
                        Path(exePath).parent_path().c_str(), &startup, &info)) {
        return false;
    }
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    return true;
}
}

