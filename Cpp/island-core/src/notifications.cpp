#include "notifications.h"
#include <set>
#include <winrt/Windows.ApplicationModel.h>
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
    Array events;
    for (unsigned index=history.items.Size(); index>0; --index) events.Append(history.items.GetAt(index-1));
    return events;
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
    if (kind==L"notice") event.SetNamedValue(L"sourceId",str(card.id));
    Array next;
    for (unsigned index=history.items.Size()>=200 ? history.items.Size()-199 : 0; index<history.items.Size(); ++index) next.Append(history.items.GetAt(index));
    next.Append(event);
    try { history.commit(next); failure.clear(); }
    catch (...) { failure = L"通知历史保存失败"; }
}

struct Notifications::Listener {
    UserNotificationListener source = UserNotificationListener::Current();
    IAsyncOperation<Collections::IVectorView<UserNotification>> pending{nullptr};
    ULONGLONG started{};
    std::set<std::pair<unsigned,int64_t>> seen;
    bool seeded = false;
    ~Listener() {
        if (pending) try { pending.Cancel(); } catch (...) {}
    }
};

Notifications::Notifications() = default;
Notifications::~Notifications() = default;

void Notifications::stop() {
    if (!listener && !retry && queue.empty() && access==L"off") return;
    listener.reset();
    queue.clear();
    access = L"off";
    message = L"应用通知已暂停";
    retry = 0;
}

DWORD Notifications::delay() const { return listener && listener->pending ? 50 : 1000; }

bool Notifications::allows(const Object& config,View id,View name) {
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

Object Notifications::status() const {
    Object status;
    status.SetNamedValue(L"access",str(access));
    status.SetNamedValue(L"message",str(message));
    status.SetNamedValue(L"listening",flag(listener && listener->seeded));
    return status;
}

void Notifications::poll(const Object& config,ULONGLONG now) {
    if (now<retry) return;
    try {
        if (!listener) listener = std::make_unique<Listener>();
        if (!listener->pending) {
            if (listener->source.GetAccessStatus()!=UserNotificationListenerAccessStatus::Allowed) {
                stop();
                access = L"denied";
                message = L"未获得 Windows 通知访问权限";
                retry = now+30000;
                return;
            }
            listener->started = now;
            listener->pending = listener->source.GetNotificationsAsync(NotificationKinds::Toast);
            return;
        }
        auto state = listener->pending.Status();
        if (state==AsyncStatus::Started && now-listener->started<400) return;
        if (state!=AsyncStatus::Completed) throw L"读取 Windows 通知失败";
        auto items = listener->pending.GetResults();
        listener->pending = nullptr;
        std::set<std::pair<unsigned,int64_t>> current;
        for (unsigned index=0; index<std::min(256u,items.Size()); ++index) {
            try {
                auto item = items.GetAt(index);
                auto key = std::pair{item.Id(),item.CreationTime().time_since_epoch().count()};
                current.insert(key);
                if (!listener->seeded || listener->seen.contains(key) || queue.size()>=8) continue;
                auto age = winrt::clock::now()-item.CreationTime();
                if (age<std::chrono::seconds(0) || age>std::chrono::seconds(10)) continue;
                auto info = item.AppInfo();
                if (!info) continue;
                auto source = clean(Text(info.AppUserModelId()),300);
                auto label = clean(Text(info.DisplayInfo().DisplayName()),80);
                if (source.empty() || label.empty() || !allows(config,source,label)) continue;
                Activity card;
                card.card = Card::notice;
                card.id = source;
                card.title = label;
                card.detail = L"收到一条新通知";
                queue.push_back(std::move(card));
            } catch (const winrt::hresult_error&) {} catch (const wchar_t*) {}
        }
        listener->seen.swap(current);
        listener->seeded = true;
        access = L"allowed";
        message = L"已连接 Windows 通知，仅显示来源应用";
        retry = now+1000;
    } catch (...) {
        stop();
        access = L"unavailable";
        message = L"Windows 通知接口不可用";
        retry = now+30000;
    }
}
}
