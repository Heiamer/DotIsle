#include "notifications.h"
#include "telemetry_policy.h"
#include "utf8_util.h"
#include "notification_cache.h"
#include "notification_core.h"
#include "notification_text.h"
#include "notification_wnf.h"
#include <atomic>
#include <map>
#include <regex>
#include <set>
#include <vector>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <winrt/Windows.UI.Notifications.h>

namespace island {
using namespace winrt::Windows::UI::Notifications;
using namespace winrt::Windows::UI::Notifications::Management;
using namespace winrt::Windows::Foundation;

static double epoch() {
    return static_cast<double>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

static bool known(View kind) {
    return kind==L"timer" || kind==L"todo" || kind==L"automation" || kind==L"notice" || kind==L"device";
}

void Notifications::load(const Path& directory,unsigned days) {
    if (directory.empty()) return;
    history.load(directory/L"history.json",16384,[](const Object& event) {
        require(known(field(event,L"kind")) && event.GetNamedNumber(L"t")>=0,L"历史记录格式无效");
        for (auto key : {L"appId",L"appName",L"title",L"body",L"date",L"clock"}) event.GetNamedString(key);
    });
    prune(days);
}

void Notifications::prune(unsigned days) {
    if (!history.error.empty()) return;
    auto cutoff = epoch()-86400.*std::clamp(days,1u,30u);
    Array next;
    for (auto event : history.items) if (event.GetObject().GetNamedNumber(L"t")>=cutoff) next.Append(event);
    while (next.Size()>200) next.RemoveAt(0);
    if (next.Size()==history.items.Size()) return;
    try { history.commit(next); }
    catch (...) { failure = L"历史记录清理失败"; }
}

void Notifications::clear(View kind) {
    require(kind.empty() || known(kind),L"未知的通知分类");
    Array next;
    if (!kind.empty()) for (auto event : history.items) if (field(event.GetObject(),L"kind")!=kind) next.Append(event);
    history.commit(next);
    failure.clear();
}

Array Notifications::list() const {
    if (cachedList && cachedDocRev == history.revision) {
        return cachedList;
    }
    Array events;
    for (unsigned index=history.items.Size(); index>0; --index) events.Append(history.items.GetAt(index-1));
    cachedList = events;
    cachedDocRev = history.revision;
    ++listRebuildCount;
    return cachedList;
}

void Notifications::record(View kind,const Activity& card,const Tasks& clock) {
    if (!history.error.empty() || !known(kind)) return;
    auto app = kind==L"timer" ? L"计时" : kind==L"todo" ? L"待办" : kind==L"device" ? L"设备" : card.title.c_str();
    auto id = kind==L"timer" ? L"LyricIsland.Timer" : kind==L"todo" ? L"LyricIsland.Todo" : kind==L"device" ? L"LyricIsland.Device" :
        kind==L"automation" ? L"LyricIsland.AppRule" : card.id.c_str();
    Object event;
    event.SetNamedValue(L"id",str(uniqueId(L"h-")));
    event.SetNamedValue(L"kind",str(kind));
    event.SetNamedValue(L"appId",str(id));
    event.SetNamedValue(L"appName",str(app));
    event.SetNamedValue(L"title",str(card.title));
    event.SetNamedValue(L"body",str(kind==L"device" ? card.value : card.detail));
    event.SetNamedValue(L"date",str(clock.today));
    event.SetNamedValue(L"clock",str(clock.now));
    event.SetNamedValue(L"t",num(epoch()));
    event.SetNamedValue(L"todoId",kind==L"todo" || kind==L"automation" ? str(card.id) : nil());
    if (kind==L"notice") {
        event.SetNamedValue(L"sourceId",str(card.id));
        if (notification_core::isVerificationCodeValue(card.value)) {
            event.SetNamedValue(L"verificationCode",str(card.value));
        }
        if (card.hasSystemNotificationId) {
            event.SetNamedValue(L"systemNotificationId",num(static_cast<double>(card.systemNotificationId)));
        }
    }
    Array next;
    for (unsigned index=history.items.Size()>=200 ? history.items.Size()-199 : 0; index<history.items.Size(); ++index) next.Append(history.items.GetAt(index));
    next.Append(event);
    try { history.commit(next); failure.clear(); }
    catch (...) { failure = L"通知历史保存失败"; }
}

struct Notifications::Listener {
    UserNotificationListener source{nullptr};
    IAsyncOperation<Collections::IVectorView<UserNotification>> pending{nullptr};
    IAsyncOperation<UserNotificationListenerAccessStatus> requesting{nullptr};
    HWND shellWindow{};
    UINT shellMessage{};
    bool shellHookReady = false;
    DWORD shellHookError = 0;
    std::map<std::wstring, ULONGLONG> lastImEmit;
    ULONGLONG started{};
    std::set<ToastIdentityKey> seen;
    AppDisplayNameCache appDisplayNameCache{
        AppDisplayNameCache::kDefaultMaxEntries,
        AppDisplayNameCache::kDefaultTtlMs};
    WnfNotificationGate wnfGate{kDefaultWnfReconcileIntervalMs};
    WnfStampSample pendingWnfSample{};
    WnfEnumerateReason pendingWnfReason = WnfEnumerateReason::InitialBaseline;
    bool seeded = false, requested = false, qqChannelChecked = false;
    // 便携版免 MSIX 本地通知库（wpndatabase.db）增量只读降级状态
    HMODULE sqliteMod{};
    int64_t wpnLastArrival = 0;
    ULONGLONG wpnLastWrite = 0;
    ULONGLONG wpnLastPoll = 0;
    bool wpnSeeded = false;
    bool wpnActive = false;
    bool pollWpnDatabaseFallback(const Object& config, ULONGLONG now,
                                 std::deque<Activity>& queue, std::deque<im::ImRawEvent>& imSignals,
                                 uint64_t& droppedCount);

    // WNF_SHEL_NOTIFICATIONS (0x0D83063EA3BC1035) 内核事件唤醒与状态戳低开销门控
    static inline std::atomic<bool> wnfDirty{false};
    using NtQueryWnfStateDataFn = LONG (NTAPI*)(
        const WnfStateName*, const void*, const void*, uint32_t*, void*, uint32_t*);
    NtQueryWnfStateDataFn queryWnfStateData{};
    void* wnfSub{};
    using WnfUnsubFn = LONG (NTAPI*)(void*);
    WnfUnsubFn wnfUnsub{};
    static LONG NTAPI onWnfNotification(uint64_t, uint32_t, const void*, uintptr_t, const void*, uint32_t) {
        wnfDirty.store(true, std::memory_order_release);
        return 0;
    }

    WnfStampSample queryCurrentWnfStamp() const {
        if (!queryWnfStateData) {
            return {};
        }
        return queryWnfStampWithRetry(
            [this](const WnfStateName* name, uint32_t* stamp, void* buf, uint32_t* bufSize) {
                return queryWnfStateData(name, nullptr, nullptr, stamp, buf, bufSize);
            });
    }

    Listener() {
        shellWindow = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"DotIsle.MessageSignal",
            WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!shellWindow) {
            shellHookError = GetLastError();
            shellHookReady = false;
        } else {
            shellMessage = RegisterWindowMessageW(L"SHELLHOOK");
            if (!shellMessage) {
                shellHookError = GetLastError();
                DestroyWindow(shellWindow);
                shellWindow = nullptr;
                shellHookReady = false;
            } else if (!RegisterShellHookWindow(shellWindow)) {
                shellHookError = GetLastError();
                DestroyWindow(shellWindow);
                shellWindow = nullptr;
                shellHookReady = false;
            } else {
                shellHookReady = true;
                shellHookError = 0;
            }
        }
        if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
            queryWnfStateData = reinterpret_cast<NtQueryWnfStateDataFn>(
                GetProcAddress(ntdll, "NtQueryWnfStateData"));
            using WnfCb = LONG (NTAPI*)(uint64_t, uint32_t, const void*, uintptr_t, const void*, uint32_t);
            using WnfSubFn = LONG (NTAPI*)(void**, uint64_t, uint32_t, WnfCb, uintptr_t, const void*, uint32_t, uint32_t);
            auto sub = reinterpret_cast<WnfSubFn>(GetProcAddress(ntdll, "RtlSubscribeWnfStateChangeNotification"));
            auto unsub = reinterpret_cast<WnfUnsubFn>(GetProcAddress(ntdll, "RtlUnsubscribeWnfStateChangeNotification"));
            if (sub && unsub) {
                constexpr uint64_t kWnfShelNotifications = 0x0D83063EA3BC1035ULL;
                if (sub(&wnfSub, kWnfShelNotifications, 0, onWnfNotification, 0, nullptr, 0, 0) == 0 && wnfSub) {
                    wnfUnsub = unsub;
                } else {
                    wnfSub = nullptr;
                }
            }
        }
    }
    ~Listener() {
        if (wnfSub && wnfUnsub) {
            wnfUnsub(wnfSub);
            wnfSub = nullptr;
        }
        if (pending) try { pending.Cancel(); } catch (...) {}
        if (requesting) try { requesting.Cancel(); } catch (...) {}
        if (shellWindow) {
            DeregisterShellHookWindow(shellWindow);
            DestroyWindow(shellWindow);
        }
        if (sqliteMod) {
            FreeLibrary(sqliteMod);
            sqliteMod = nullptr;
        }
    }
};

static int64_t realEpochMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

static bool safeJsonBool(const Object& obj, std::wstring_view key, bool fallback) {
    auto v = obj.TryLookup(key);
    if (v && v.ValueType() == JsonValueType::Boolean) {
        return v.GetBoolean();
    }
    return fallback;
}

static bool imAggregatorEnabledInConfig(const Object& config) {
    auto imVal = config.TryLookup(L"ImAggregator");
    if (imVal && imVal.ValueType() == JsonValueType::Object) {
        return safeJsonBool(imVal.GetObject(), L"enabled", false);
    }
    return false;
}

static bool imPlatformEnabledInConfig(const Object& config, im::ImPlatform platform) {
    auto imVal = config.TryLookup(L"ImAggregator");
    if (imVal && imVal.ValueType() == JsonValueType::Object) {
        auto imObj = imVal.GetObject();
        if (!safeJsonBool(imObj, L"enabled", false)) return false;
        const bool defaultPlatform = (platform != im::ImPlatform::WeChat);
        return safeJsonBool(imObj, im::platformKey(platform), defaultPlatform);
    }
    return false;
}

static std::wstring canonicalImAppId(im::ImPlatform platform, const std::wstring& fallbackExe) {
    switch (platform) {
        case im::ImPlatform::WeChat: return L"WeChat";
        case im::ImPlatform::WeCom: return L"WXWork";
        case im::ImPlatform::Feishu: return L"Feishu";
        case im::ImPlatform::DingTalk: return L"DingTalk";
        case im::ImPlatform::QQ: return L"QQ";
        case im::ImPlatform::Discord: return L"Discord";
        case im::ImPlatform::Telegram: return L"Telegram";
        default: return fallbackExe;
    }
}

static bool identifyImExe(HWND hwnd, im::ImPlatform& platform, std::wstring& appId, std::wstring& appName, std::wstring& windowTitle, std::wstring& legacySettingKey) {
    if (!hwnd) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return false;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return false;
    wchar_t path[1024]{};
    DWORD len = ARRAYSIZE(path);
    bool ok = QueryFullProcessImageNameW(proc, 0, path, &len) != 0;
    CloseHandle(proc);
    if (!ok || len == 0) return false;
    std::wstring full(path, len);
    platform = im::identifyPlatform(full);
    if (platform == im::ImPlatform::Unknown) return false;
    auto slash = full.find_last_of(L"\\/");
    std::wstring exeName = (slash == std::wstring::npos) ? full : full.substr(slash + 1);
    // 保留无 .exe 的规范 appId（WeChat/WXWork/Feishu/DingTalk），兼容用户既有通知黑白名单
    appId = canonicalImAppId(platform, exeName);
    appName = std::wstring(im::platformDisplayName(platform));
    legacySettingKey = std::wstring(im::platformLegacySettingKey(platform));
    wchar_t titleBuf[256]{};
    int titleLen = GetWindowTextW(hwnd, titleBuf, ARRAYSIZE(titleBuf));
    windowTitle = (titleLen > 0) ? std::wstring(titleBuf, static_cast<size_t>(titleLen)) : std::wstring{};
    return true;
}

Notifications::Notifications() = default;
Notifications::~Notifications() = default;

void Notifications::stop() {
    if (!listener && !retry && queue.empty() && imSignals.empty() && activatedImPlatforms.empty() && access==L"off") return;
    listener.reset();
    queue.clear();
    imSignals.clear();
    activatedImPlatforms.clear();
    access = L"off";
    message = L"应用通知已暂停";
    retry = 0;
}

DWORD Notifications::delay(bool standby) const {
    return static_cast<DWORD>(telemetry::computeNotificationDelayMs(listener && listener->pending, standby));
}

bool Notifications::allows(const Object& config,View id,View name) {
    auto containsCI = [](View hay, View needle) {
        if (hay.empty() || needle.empty() || hay.size() < needle.size()) return false;
        std::wstring h(hay), n(needle);
        std::ranges::transform(h, h.begin(), towlower);
        std::ranges::transform(n, n.begin(), towlower);
        return h.find(n) != std::wstring::npos;
    };
    struct ImToggle { View key; im::ImPlatform plat; View tokenA; View tokenB; View tokenC; };
    constexpr ImToggle imToggles[]{
        {L"WeChatMessageHintsEnabled", im::ImPlatform::WeChat, L"wechat", L"weixin", L"微信"},
        {L"WeComMessageHintsEnabled", im::ImPlatform::WeCom, L"wxwork", L"wecom", L"企业微信"},
        {L"FeishuMessageHintsEnabled", im::ImPlatform::Feishu, L"feishu", L"lark", L"飞书"},
        {L"DingTalkMessageHintsEnabled", im::ImPlatform::DingTalk, L"dingtalk", L"ding", L"钉钉"},
    };
    const bool aggOn = imAggregatorEnabledInConfig(config);
    for (const auto& rule : imToggles) {
        if (containsCI(id, rule.tokenA) || containsCI(name, rule.tokenA) ||
            containsCI(id, rule.tokenB) || containsCI(name, rule.tokenB) ||
            containsCI(id, rule.tokenC) || containsCI(name, rule.tokenC)) {
            // 若新版 IM 聚合器已显式启用该平台，直接放行，不再被旧版 *MessageHintsEnabled 开关误杀
            if (aggOn && imPlatformEnabledInConfig(config, rule.plat)) {
                break;
            }
            if (config.HasKey(rule.key) && !config.GetNamedBoolean(rule.key)) {
                return false;
            }
        }
    }
    auto match = [&](View key) {
        for (auto item : config.GetNamedArray(key)) {
            auto token = item.GetString();
            auto equal = [&](View candidate) {
                return !candidate.empty() && CompareStringOrdinal(candidate.data(),static_cast<int>(candidate.size()),token.c_str(),-1,TRUE)==CSTR_EQUAL;
            };
            if (equal(id) || equal(name)) return true;
        }
        return false;
    };
    return (!config.GetNamedBoolean(L"NotificationWhitelistEnabled") || match(L"NotificationAllowedApps")) &&
        (!config.GetNamedBoolean(L"NotificationBlacklistEnabled") || !match(L"NotificationBlockedApps"));
}

Text Notifications::extractVerificationCode(View text) {
    return notification_core::extractVerificationCodeCore(text);
}

bool Notifications::isAppAllowedByWindowsRegistry(View appId) {
    auto subkey = notification_core::buildWindowsAppNotificationRegSubkey(appId);
    if (!subkey) return true;
    DWORD enabledVal = 1;
    DWORD size = sizeof(enabledVal);
    const LONG rc = RegGetValueW(
        HKEY_CURRENT_USER,
        subkey->c_str(),
        L"Enabled",
        RRF_RT_REG_DWORD,
        nullptr,
        &enabledVal,
        &size);
    if (rc == ERROR_SUCCESS && size == sizeof(enabledVal)) {
        return notification_core::shouldAllowByWindowsRegistry(static_cast<uint32_t>(enabledVal));
    }
    return notification_core::shouldAllowByWindowsRegistry(std::nullopt);
}

bool Notifications::removeSystemNotification(uint32_t notificationId) {
    if (!listener || !listener->source || access != L"allowed") {
        return false;
    }
    try {
        listener->source.RemoveNotification(notificationId);
        for (auto it = listener->seen.begin(); it != listener->seen.end();) {
            if (it->notificationId == notificationId) {
                it = listener->seen.erase(it);
            } else {
                ++it;
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

void Notifications::requestReprobe() {
    retry = 0;
    if (listener) {
        if (listener->pending) {
            try { listener->pending.Cancel(); } catch (...) {}
            listener->pending = nullptr;
        }
        if (listener->requesting) {
            try { listener->requesting.Cancel(); } catch (...) {}
            listener->requesting = nullptr;
        }
        listener->requested = false;
        listener->wpnLastPoll = 0;
        listener->wnfGate.reset();
        Notifications::Listener::wnfDirty.store(true, std::memory_order_release);
    }
}

size_t Notifications::purgeQueuedByApp(View appId) {
    if (appId.empty()) return 0;
    size_t removed = 0;
    for (auto it = queue.begin(); it != queue.end();) {
        if (notification_core::equalsIgnoreCaseAscii(it->id, appId) ||
            notification_core::equalsIgnoreCaseAscii(it->title, appId)) {
            it = queue.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    return removed;
}

Object Notifications::status() const {
    Object status;
    status.SetNamedValue(L"access",str(access));
    status.SetNamedValue(L"message",str(message));
    status.SetNamedValue(L"listening",flag(listener && listener->seeded));
    status.SetNamedValue(L"shellHookReady",flag(listener && listener->shellHookReady));
    status.SetNamedValue(L"shellHookError",num(static_cast<double>(listener ? listener->shellHookError : 0u)));
    status.SetNamedValue(L"droppedCount",num(static_cast<double>(droppedCount)));
    return status;
}

static std::wstring utf8ToWideLocal(const char* src, int len) {
    return island::utf8::utf8ToWide(src, len);
}

static std::string wideToUtf8Local(std::wstring_view src) {
    return island::utf8::wideToUtf8(src);
}

template <typename Fn>
struct ScopeGuard {
    Fn fn;
    explicit ScopeGuard(Fn f) : fn(std::move(f)) {}
    ScopeGuard(const ScopeGuard&) = delete;
    ScopeGuard& operator=(const ScopeGuard&) = delete;
    ~ScopeGuard() { fn(); }
};

static ULONGLONG fileWriteStamp(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return 0;
    ULARGE_INTEGER uli{};
    uli.LowPart = fad.ftLastWriteTime.dwLowDateTime;
    uli.HighPart = fad.ftLastWriteTime.dwHighDateTime;
    return uli.QuadPart;
}

// 便携版免 MSIX 降级通道：动态加载系统内置 winsqlite3.dll，只读增量监听 wpndatabase.db 中的真实 Toast 通知
bool Notifications::Listener::pollWpnDatabaseFallback(const Object& config, ULONGLONG now,
                                                      std::deque<Activity>& queue, std::deque<im::ImRawEvent>& imSignals,
                                                      uint64_t& droppedCount) {
    auto* self = this;
    const bool woken = wnfDirty.exchange(false, std::memory_order_acq_rel);
    if (!woken && self->wpnLastPoll && now - self->wpnLastPoll < 1500) return self->wpnActive;
    self->wpnLastPoll = now;

    if (!self->sqliteMod) {
        self->sqliteMod = LoadLibraryW(L"winsqlite3.dll");
        if (!self->sqliteMod) return false;
    }
    using fn_open_v2 = int (__cdecl*)(const char*, void**, int, const char*);
    using fn_close = int (__cdecl*)(void*);
    using fn_prepare_v2 = int (__cdecl*)(void*, const char*, int, void**, const char**);
    using fn_step = int (__cdecl*)(void*);
    using fn_finalize = int (__cdecl*)(void*);
    using fn_col_int64 = int64_t (__cdecl*)(void*, int);
    using fn_col_text = const unsigned char* (__cdecl*)(void*, int);
    using fn_col_bytes = int (__cdecl*)(void*, int);
    using fn_bind_int64 = int (__cdecl*)(void*, int, int64_t);

    auto pOpen = reinterpret_cast<fn_open_v2>(GetProcAddress(self->sqliteMod, "sqlite3_open_v2"));
    auto pClose = reinterpret_cast<fn_close>(GetProcAddress(self->sqliteMod, "sqlite3_close"));
    auto pPrep = reinterpret_cast<fn_prepare_v2>(GetProcAddress(self->sqliteMod, "sqlite3_prepare_v2"));
    auto pStep = reinterpret_cast<fn_step>(GetProcAddress(self->sqliteMod, "sqlite3_step"));
    auto pFin = reinterpret_cast<fn_finalize>(GetProcAddress(self->sqliteMod, "sqlite3_finalize"));
    auto pInt64 = reinterpret_cast<fn_col_int64>(GetProcAddress(self->sqliteMod, "sqlite3_column_int64"));
    auto pText = reinterpret_cast<fn_col_text>(GetProcAddress(self->sqliteMod, "sqlite3_column_text"));
    auto pBytes = reinterpret_cast<fn_col_bytes>(GetProcAddress(self->sqliteMod, "sqlite3_column_bytes"));
    auto pBind64 = reinterpret_cast<fn_bind_int64>(GetProcAddress(self->sqliteMod, "sqlite3_bind_int64"));
    if (!pOpen || !pClose || !pPrep || !pStep || !pFin || !pInt64 || !pText || !pBytes || !pBind64) return false;

    wchar_t localApp[MAX_PATH]{};
    DWORD nEnv = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (nEnv == 0 || nEnv >= MAX_PATH) return false;
    std::wstring dbSrc = std::wstring(localApp) + L"\\Microsoft\\Windows\\Notifications\\wpndatabase.db";
    ULONGLONG stamp = fileWriteStamp(dbSrc) ^ (fileWriteStamp(dbSrc + L"-wal") << 1);
    if (stamp == 0) return false;
    if (self->wpnSeeded && stamp == self->wpnLastWrite) {
        self->wpnActive = true;
        return true;
    }

    wchar_t tempDir[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, tempDir)) return false;
    std::wstring tmpDb = std::wstring(tempDir) + L"dotisle_wpn_ro.db";
    if (!CopyFileW(dbSrc.c_str(), tmpDb.c_str(), FALSE)) return self->wpnActive;
    CopyFileW((dbSrc + L"-wal").c_str(), (tmpDb + L"-wal").c_str(), FALSE);
    CopyFileW((dbSrc + L"-shm").c_str(), (tmpDb + L"-shm").c_str(), FALSE);

    void* db = nullptr;
    ScopeGuard closeDb([&]() {
        if (db) {
            pClose(db);
            db = nullptr;
        }
    });
    constexpr int kReadOnly = 0x00000001;
    std::string tmpUtf8 = wideToUtf8Local(tmpDb);
    if (pOpen(tmpUtf8.c_str(), &db, kReadOnly, nullptr) != 0 || !db) {
        return self->wpnActive;
    }

    self->wpnLastWrite = stamp;
    self->wpnActive = true;

    if (!self->wpnSeeded) {
        void* stmt = nullptr;
        ScopeGuard finStmt([&]() {
            if (stmt) {
                pFin(stmt);
                stmt = nullptr;
            }
        });
        if (pPrep(db, "SELECT IFNULL(MAX(ArrivalTime), 0) FROM Notification", -1, &stmt, nullptr) == 0 && stmt) {
            if (pStep(stmt) == 100) {
                self->wpnLastArrival = pInt64(stmt, 0);
            }
        }
        self->wpnSeeded = true;
        return true;
    }

    void* stmt = nullptr;
    ScopeGuard finStmt([&]() {
        if (stmt) {
            pFin(stmt);
            stmt = nullptr;
        }
    });
    const char* sql =
        "SELECT n.ArrivalTime, h.PrimaryId, CAST(n.Payload AS TEXT) "
        "FROM Notification n JOIN NotificationHandler h ON n.HandlerId = h.RecordId "
        "WHERE n.ArrivalTime > ?1 ORDER BY n.ArrivalTime ASC LIMIT 16";
    if (pPrep(db, sql, -1, &stmt, nullptr) == 0 && stmt) {
        pBind64(stmt, 1, self->wpnLastArrival);
        while (pStep(stmt) == 100) {
            int64_t arrival = pInt64(stmt, 0);
            if (arrival > self->wpnLastArrival) self->wpnLastArrival = arrival;
            const char* pidRaw = reinterpret_cast<const char*>(pText(stmt, 1));
            int pidLen = pBytes(stmt, 1);
            const char* payRaw = reinterpret_cast<const char*>(pText(stmt, 2));
            int payLen = pBytes(stmt, 2);
            if (!pidRaw || !payRaw || pidLen <= 0 || payLen <= 0) continue;

            std::wstring toastSource = sanitizeToastText(utf8ToWideLocal(pidRaw, pidLen), 300);
            if (toastSource.empty()) continue;
            std::wstring payload = utf8ToWideLocal(payRaw, payLen);
            auto texts = extractToastTextNodes(payload, 160);
            if (texts.empty()) continue;

            auto imPlat = im::identifyPlatform(toastSource, texts[0]);
            std::wstring label = (imPlat != im::ImPlatform::Unknown)
                ? std::wstring(im::platformDisplayName(imPlat))
                : toastSource;
            if (label.empty() || !Notifications::allows(config, toastSource, label) ||
                !Notifications::isAppAllowedByWindowsRegistry(toastSource)) continue;

            Text toastTitle = texts[0];
            Text toastBody;
            Text summary;
            for (size_t i = 0; i < texts.size(); ++i) {
                if (i > 0) {
                    if (!toastBody.empty()) toastBody += L" · ";
                    toastBody += texts[i];
                }
                if (!summary.empty()) summary += L" · ";
                summary += texts[i];
            }

            Text otp;
            if (safeJsonBool(config, L"VerificationCodeEnabled", true)) {
                otp = Notifications::extractVerificationCode(summary);
            }

            if (otp.empty() && imPlat != im::ImPlatform::Unknown && imPlatformEnabledInConfig(config, imPlat) && imSignals.size() < 32) {
                im::ImRawEvent ev;
                ev.platform = imPlat;
                ev.appId = toastSource;
                ev.appName = label;
                ev.toastTitle = toastTitle;
                ev.toastBody = toastBody;
                ev.timestampMs = realEpochMs();
                imSignals.push_back(std::move(ev));
            } else {
                Activity card;
                card.card = Card::notice;
                card.id = toastSource;
                card.title = label;
                card.detail = sanitizeToastText(summary, 160);
                card.value = otp;
                enqueueNoticeWithOtpPriority(
                    queue,
                    std::move(card),
                    kMaxNotificationQueueSize,
                    droppedCount,
                    [](const Activity& item) { return !item.value.empty(); });
            }
        }
    }
    return true;
}

void Notifications::poll(const Object& config,ULONGLONG now) {
    if (!listener) {
        try { listener = std::make_unique<Listener>(); } catch (...) {}
    }
    // 1. 消费 Windows Shell Hook 信号：
    //    - HSHELL_WINDOWACTIVATED (4) / HSHELL_RUDEAPPACTIVATED (0x8004)：用户切回 IM 客户端时自动清除未读提醒
    //    - HSHELL_FLASH (0x8006)：仅对微信/钉钉/飞书/企微的合法主窗口生效（QQ/Telegram/Discord 严格走 Windows 系统通知通道，杜绝悬浮窗误报）
    if (listener && listener->shellWindow) {
        MSG msg{};
        const bool aggregatorOn = imAggregatorEnabledInConfig(config);
        auto rootOwnerOf = [](HWND hwnd) -> HWND {
            if (!hwnd) return nullptr;
            HWND root = GetAncestor(hwnd, GA_ROOTOWNER);
            return root ? root : hwnd;
        };
        auto isValidFlashMainWindow = [](im::ImPlatform plat, HWND hwnd) -> bool {
            if (!hwnd) return false;
            const bool hasOwner = GetWindow(hwnd, GW_OWNER) != nullptr;
            const uint32_t style = static_cast<uint32_t>(GetWindowLongW(hwnd, GWL_STYLE));
            const uint32_t exStyle = static_cast<uint32_t>(GetWindowLongW(hwnd, GWL_EXSTYLE));
            wchar_t clsBuf[128]{};
            int clsLen = GetClassNameW(hwnd, clsBuf, ARRAYSIZE(clsBuf));
            std::wstring_view cls(clsBuf, clsLen > 0 ? static_cast<size_t>(clsLen) : 0u);
            return im::isFlashMainFrameWindow(plat, cls, style, exStyle, hasOwner);
        };
        for (int i = 0; i < 64 && PeekMessageW(&msg, listener->shellWindow, 0, 0, PM_REMOVE); ++i) {
            if (msg.message == listener->shellMessage &&
                (msg.wParam == 4 || msg.wParam == 0x8004 || msg.wParam == 0x8006)) {
                HWND target = rootOwnerOf(reinterpret_cast<HWND>(msg.lParam));
                im::ImPlatform platform = im::ImPlatform::Unknown;
                std::wstring imId, imName, winTitle, legacyKey;
                if (identifyImExe(target, platform, imId, imName, winTitle, legacyKey)) {
                    if (msg.wParam == 4 || msg.wParam == 0x8004) {
                        if (activatedImPlatforms.size() < 16) {
                            activatedImPlatforms.push_back(platform);
                        }
                    } else if (im::platformUsesTaskbarFlash(platform) && isValidFlashMainWindow(platform, target)) {
                        // 若当前前台窗口（或其根属主）已属于同一 IM 平台，不重复弹出闪烁提醒
                        HWND fgRoot = rootOwnerOf(GetForegroundWindow());
                        im::ImPlatform fgPlat = im::ImPlatform::Unknown;
                        std::wstring fgId, fgName, fgTitle, fgLegacy;
                        const bool samePlatformFg = (fgRoot == target) ||
                            (fgRoot && identifyImExe(fgRoot, fgPlat, fgId, fgName, fgTitle, fgLegacy) && fgPlat == platform);
                        auto it = listener->lastImEmit.find(imId);
                        if (aggregatorOn) {
                            bool enabled = imPlatformEnabledInConfig(config, platform);
                            bool cooled = (it == listener->lastImEmit.end() || now - it->second >= 2000);
                            if (enabled && !samePlatformFg && cooled && imSignals.size() < 32 && allows(config, imId, imName)) {
                                if (listener->lastImEmit.size() > 128) {
                                    for (auto mit = listener->lastImEmit.begin(); mit != listener->lastImEmit.end();) {
                                        if (now - mit->second > 600000) mit = listener->lastImEmit.erase(mit);
                                        else ++mit;
                                    }
                                }
                                listener->lastImEmit[imId] = now;
                                im::ImRawEvent ev;
                                ev.platform = platform;
                                ev.appId = imId;
                                ev.appName = imName;
                                // 办公 IM（钉钉/飞书/企微）仅提示有新消息，不拿主窗口标题猜测联系人
                                ev.windowTitle = (platform == im::ImPlatform::WeChat) ? winTitle : std::wstring{};
                                ev.timestampMs = realEpochMs();
                                ev.windowHandle = reinterpret_cast<uintptr_t>(target);
                                imSignals.push_back(std::move(ev));
                            }
                        } else if (!legacyKey.empty()) {
                            // IM 聚合器关闭时，平滑回退旧版轻量任务栏提醒路径
                            bool enabled = safeJsonBool(config, legacyKey, false);
                            bool cooled = (it == listener->lastImEmit.end() || now - it->second >= 8000);
                            if (enabled && !samePlatformFg && cooled && allows(config, imId, imName)) {
                                if (listener->lastImEmit.size() > 128) {
                                    for (auto mit = listener->lastImEmit.begin(); mit != listener->lastImEmit.end();) {
                                        if (now - mit->second > 600000) mit = listener->lastImEmit.erase(mit);
                                        else ++mit;
                                    }
                                }
                                listener->lastImEmit[imId] = now;
                                Activity card;
                                card.card = Card::notice;
                                card.id = imId;
                                card.title = imName;
                                card.detail = L"有新消息";
                                enqueueNoticeWithOtpPriority(
                                    queue,
                                    std::move(card),
                                    kMaxNotificationQueueSize,
                                    droppedCount,
                                    [](const Activity& item) { return !item.value.empty(); });
                            }
                        }
                    }
                }
            }
            DispatchMessageW(&msg);
        }
    }

    const bool wnfWoken = listener && Notifications::Listener::wnfDirty.load(std::memory_order_acquire);
    if (!wnfWoken && now < retry) return;
    try {
        if (!listener) listener = std::make_unique<Listener>();
        if (!listener->source) listener->source = UserNotificationListener::Current();
        if (listener->requesting) {
            if (listener->requesting.Status() == AsyncStatus::Started) return;
            listener->requesting = nullptr;
        }
        if (!listener->pending) {
            auto st = listener->source.GetAccessStatus();
            if (st == UserNotificationListenerAccessStatus::Unspecified && !listener->requested) {
                listener->requested = true;
                listener->requesting = listener->source.RequestAccessAsync();
                return;
            }
            if (st != UserNotificationListenerAccessStatus::Allowed) {
                listener->wnfGate.reset();
                listener->appDisplayNameCache.clear();
                listener->qqChannelChecked = false;
                bool wpnOk = false;
                if (listener) {
                    try {
                        wpnOk = listener->pollWpnDatabaseFallback(config, now, queue, imSignals, droppedCount);
                    } catch (...) {
                        wpnOk = false;
                    }
                }
                const bool hookOk = listener && listener->shellHookReady;
                const uint32_t hookErr = listener ? static_cast<uint32_t>(listener->shellHookError) : 0u;
                if (wpnOk) {
                    access = L"wpn_db";
                    message = buildNotificationStatusMessage(NotificationFallbackMode::WpnDb, hookOk, hookErr);
                    retry = now + 1500;
                } else {
                    access = L"denied";
                    message = buildNotificationStatusMessage(NotificationFallbackMode::Denied, hookOk, hookErr);
                    retry = now + 15000;
                }
                return;
            }
            if (!listener->qqChannelChecked && imPlatformEnabledInConfig(config, im::ImPlatform::QQ)) {
                listener->qqChannelChecked = true;
                try {
                    auto notifier = ToastNotificationManager::CreateToastNotifier(L"QQ");
                    (void)notifier.Setting();
                } catch (const winrt::hresult_error& err) {
                    // 0x80070490 (ERROR_NOT_FOUND): Windows 缺少 QQ 桌面发送者记录，静默发送并立刻移除一条不弹窗测试通知以初始化通道
                    if (err.code() == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) {
                        try {
                            auto notifier = ToastNotificationManager::CreateToastNotifier(L"QQ");
                            winrt::Windows::Data::Xml::Dom::XmlDocument xml;
                            xml.LoadXml(
                                L"<toast><visual><binding template='ToastGeneric'>"
                                L"<text>点屿 QQ 通知诊断</text>"
                                L"<text>这是本机通道初始化测试，不是聊天消息。</text>"
                                L"</binding></visual><audio silent='true'/></toast>");
                            ToastNotification toast(xml);
                            toast.SuppressPopup(true);
                            toast.Tag(L"dotisle_qq_probe");
                            toast.Group(L"dotisle_diag");
                            notifier.Show(toast);
                            ToastNotificationManager::History().Remove(L"dotisle_qq_probe", L"dotisle_diag", L"QQ");
                        } catch (...) {}
                    }
                } catch (...) {}
            }
            Notifications::Listener::wnfDirty.exchange(false, std::memory_order_acq_rel);
            const WnfStampSample sample = listener->queryCurrentWnfStamp();
            const WnfGateDecision decision = listener->wnfGate.evaluate(now, sample);
            if (!decision.shouldEnumerate) {
                retry = now + 1000;
                return;
            }
            listener->pendingWnfSample = sample;
            listener->pendingWnfReason = decision.reason;
            listener->started = now;
            listener->pending = listener->source.GetNotificationsAsync(NotificationKinds::Toast);
            return;
        }
        auto state = listener->pending.Status();
        if (state==AsyncStatus::Started && now-listener->started<400) return;
        if (state!=AsyncStatus::Completed) throw L"读取 Windows 通知失败";
        auto items = listener->pending.GetResults();
        listener->pending = nullptr;
        const auto maxToastAge = std::chrono::milliseconds(
            listener->wnfGate.effectiveMaxToastAgeMs(now, listener->pendingWnfReason));
        std::set<ToastIdentityKey> current;
        for (unsigned index=0; index<std::min(256u,items.Size()); ++index) {
            try {
                auto item = items.GetAt(index);
                const ToastIdentityKey key{item.Id(), item.CreationTime().time_since_epoch().count()};
                current.insert(key);
                if (!listener->seeded || listener->seen.contains(key)) continue;
                auto age = winrt::clock::now()-item.CreationTime();
                if (age<std::chrono::milliseconds(0) || age>maxToastAge) continue;
                auto info = item.AppInfo();
                if (!info) continue;
                const Text source = clean(Text(info.AppUserModelId()), 300);
                if (source.empty()) continue;
                const Text label = resolveAppDisplayName(
                    listener->appDisplayNameCache, source, now, [&]() {
                        return clean(Text(info.DisplayInfo().DisplayName()), 80);
                    });
                if (label.empty() || !allows(config,source,label) || !isAppAllowedByWindowsRegistry(source)) continue;
                Activity card;
                card.card = Card::notice;
                card.id = source;
                card.title = label;
                card.detail = L"收到一条新通知";
                card.systemNotificationId = item.Id();
                card.hasSystemNotificationId = true;
                Text toastTitle, toastBody;
                try {
                    if (auto visual = item.Notification().Visual()) {
                        if (auto binding = visual.GetBinding(KnownNotificationBindings::ToastGeneric())) {
                            auto texts = binding.GetTextElements();
                            Text summary;
                            for (unsigned t = 0; t < std::min(3u, texts.Size()); ++t) {
                                auto piece = clean(Text(texts.GetAt(t).Text()), 120);
                                if (piece.empty()) continue;
                                if (t == 0) {
                                    toastTitle = piece;
                                } else {
                                    if (!toastBody.empty()) toastBody += L" · ";
                                    toastBody += piece;
                                }
                                if (!summary.empty()) summary += L" · ";
                                summary += piece;
                            }
                            if (!summary.empty()) {
                                card.detail = clean(summary, 160);
                                if (safeJsonBool(config, L"VerificationCodeEnabled", true)) {
                                    auto code = extractVerificationCode(card.detail);
                                    if (!code.empty()) card.value = code;
                                }
                            }
                        }
                    }
                } catch (...) {}
                if (toastTitle == L"点屿 QQ 通知诊断") continue;
                auto imPlat = im::identifyPlatform(source, label);
                // 含验证码的通知走单一验证码管线（不重复入 IM 聚合器避免双弹窗与正文泄露）
                if (card.value.empty() && imPlat != im::ImPlatform::Unknown && imPlatformEnabledInConfig(config, imPlat) && imSignals.size() < 32) {
                    auto createdSys = winrt::clock::to_sys(item.CreationTime());
                    int64_t createdMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                        createdSys.time_since_epoch()).count();
                    im::ImRawEvent ev;
                    ev.platform = imPlat;
                    ev.appId = source;
                    ev.appName = label;
                    ev.toastTitle = toastTitle;
                    ev.toastBody = toastBody;
                    ev.timestampMs = createdMs > 0 ? createdMs : realEpochMs();
                    imSignals.push_back(std::move(ev));
                } else {
                    enqueueNoticeWithOtpPriority(
                        queue,
                        std::move(card),
                        kMaxNotificationQueueSize,
                        droppedCount,
                        [](const Activity& item) { return !item.value.empty(); });
                }
            } catch (const winrt::hresult_error&) {} catch (const wchar_t*) {}
        }
        listener->seen.swap(current);
        listener->seeded = true;
        listener->wnfGate.recordEnumerationCompleted(now, listener->pendingWnfSample);
        access = L"allowed";
        message = L"已连接 Windows 通知，仅显示来源应用";
        retry = now+1000;
    } catch (...) {
        if (listener) {
            listener->pending = nullptr;
            listener->requesting = nullptr;
            listener->source = nullptr;
            listener->wnfGate.reset();
            listener->appDisplayNameCache.clear();
        }
        bool wpnOk = false;
        if (listener) {
            try {
                wpnOk = listener->pollWpnDatabaseFallback(config, now, queue, imSignals, droppedCount);
            } catch (...) {
                wpnOk = false;
            }
        }
        const bool hookOk = listener && listener->shellHookReady;
        const uint32_t hookErr = listener ? static_cast<uint32_t>(listener->shellHookError) : 0u;
        if (wpnOk) {
            access = L"wpn_db";
            message = buildNotificationStatusMessage(NotificationFallbackMode::WpnDb, hookOk, hookErr);
            retry = now + 1500;
        } else {
            access = L"unavailable";
            message = buildNotificationStatusMessage(NotificationFallbackMode::Unavailable, hookOk, hookErr);
            retry = now + 15000;
        }
    }
}
}
