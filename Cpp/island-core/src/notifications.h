#pragma once
#include "store.h"

namespace island {
struct Notifications {
    Notifications();
    ~Notifications();
    Document history;
    Text failure;
    void load(const Path& directory, unsigned days);
    void prune(unsigned days);
    void clear(View kind);
    Array list() const;
    Text record(View kind, const Activity& card, const Tasks& clock, bool unread = false);
    unsigned unreadCount() const;
    bool markRead(View id);
    bool markAllRead();
    bool dismiss(View id);
    Object status() const;
    static bool allows(const Object& config, View id, View name);
    static Text extractVerificationCode(View text);
    void stop();
    void recheck();
    void poll(const Object& config, ULONGLONG now);
    std::deque<Activity> queue;
    DWORD delay() const;

private:
    struct Listener;
    std::unique_ptr<Listener> listener;
    Text access = L"off", message = L"应用通知已暂停";
    ULONGLONG retry = 0;
};
} // namespace island
