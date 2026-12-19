#pragma once
#include "store.h"

namespace island {
struct Statistics {
    Object screen, focus;
    Path screenFile, focusFile;
    bool screenDirty = false, focusDirty = false, locked = true;
    Text date, error;
    ULONGLONG awake = 0;
    void load(const Path& directory, View today);
    void record(View today, double sinceMidnight, double observed, bool present, double focused);
    void sample(View today, ULONGLONG elapsed, ULONGLONG unbiased, bool sessionLocked, double focused);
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
    void load(const Path& directory, View today);
    void operate(View command, const Object& value, const Object& response);
    void poll(const Tasks& clock, ULONGLONG awake, bool entry, bool daily, bool allowed);
    void sample(const Tasks& clock, Text path, double elapsed, bool entry, bool daily, bool allowed);
    void stop();
    void flush();
    void resetDay(View today);
    Array list() const;
    Object foreground() const;
    uint64_t revision() const { return revision_; }
    uint64_t listRebuilds() const { return listRebuilds_; }
    void invalidate() {
        ++revision_;
        cachedList_ = nullptr;
    }

private:
    uint64_t revision_ = 0;
    mutable Array cachedList_{nullptr};
    mutable uint64_t cachedRevision_ = UINT64_MAX;
    mutable Text cachedDate_;
    mutable uint64_t listRebuilds_ = 0;
};
} // namespace island
