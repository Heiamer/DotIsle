#pragma once
#include "store.h"

namespace island {
struct Statistics {
    Object screen, focus;
    Path screenFile, focusFile;
    bool screenDirty = false, focusDirty = false, locked = true;
    Text date, error;
    ULONGLONG awake = 0;
    void load(const Path& directory,View today);
    void record(View today,double sinceMidnight,double observed,bool present,double focused);
    void sample(View today,ULONGLONG elapsed,ULONGLONG unbiased,bool sessionLocked,double focused);
    void snapshot(const Object& state) const;
    void flush();
};

struct Rules {
    Document rules;
    Path usageFile;
    Text date, current;
    Object usage;
    bool dirty = false, unreadable = false, monitoring = false;
    unsigned segment = 0;
    ULONGLONG nextPoll = 0, lastAwake = 0;
    std::deque<Activity> alerts;
    uint64_t usageRevision = 1;
    mutable Array cachedList{nullptr};
    mutable uint64_t cachedDocRev = 0;
    mutable uint64_t cachedUsageRev = 0;
    mutable Text cachedDate;
    mutable uint64_t listRebuildCount = 0;
    void load(const Path& directory, View today);
    void operate(View command,const Object& value,const Object& response);
    void poll(const Tasks& clock,ULONGLONG awake,bool entry,bool daily,bool allowed);
    void sample(const Tasks& clock,Text path,double elapsed,bool entry,bool daily,bool allowed);
    void stop();
    void flush();
    Array list() const;
    Object foreground() const;
};
}
