#pragma once
#include "store.h"
#include "im_aggregator.h"

namespace island {
struct Notifications {
    Notifications();
    ~Notifications();
    Document history;
    Text failure;
    mutable Array cachedList{nullptr};
    mutable uint64_t cachedDocRev = 0;
    mutable uint64_t listRebuildCount = 0;
    void load(const Path& directory,unsigned days);
    void prune(unsigned days);
    void clear(View kind);
    Array list() const;
    void record(View kind,const Activity& card,const Tasks& clock);
    Object status() const;
    static bool allows(const Object& config,View id,View name);
    static bool isAppAllowedByWindowsRegistry(View appId);
    static Text extractVerificationCode(View text);
    bool removeSystemNotification(uint32_t notificationId);
    void requestReprobe();
    size_t purgeQueuedByApp(View appId);
    void stop();
    void poll(const Object& config,ULONGLONG now);
    std::deque<Activity> queue;
    std::deque<im::ImRawEvent> imSignals;
    std::deque<im::ImPlatform> activatedImPlatforms;
    DWORD delay(bool standby = false) const;
private:
    struct Listener;
    std::unique_ptr<Listener> listener;
    Text access = L"off", message = L"应用通知已暂停";
    ULONGLONG retry = 0;
    uint64_t droppedCount = 0;
};
}
