#include "tracking.h"
#include "tracking_hourly_core.h"

namespace island {
using namespace std::chrono;

static Text dayKey(sys_days day) {
    return std::format(L"{:%Y-%m-%d}",year_month_day(day));
}

static tracking_hourly::HourlyBuckets readHourlyBuckets(const Object& dayObj, View key) {
    tracking_hourly::HourlyBuckets buckets{};
    auto raw = dayObj.TryLookup(key);
    if (!raw || raw.ValueType() != JsonValueType::Array) {
        return buckets;
    }
    auto arr = raw.GetArray();
    const uint32_t count = std::min<uint32_t>(arr.Size(), static_cast<uint32_t>(tracking_hourly::kHoursPerDay));
    for (uint32_t i = 0; i < count; ++i) {
        auto elem = arr.GetAt(i);
        if (elem && elem.ValueType() == JsonValueType::Number) {
            const double v = elem.GetNumber();
            if (tracking_hourly::isValidHourlyBucketValue(v)) {
                buckets[i] = v;
            }
        }
    }
    return buckets;
}

static Array hourlyBucketsToJson(const tracking_hourly::HourlyBuckets& buckets) {
    Array arr;
    for (double v : buckets) {
        arr.Append(num(v));
    }
    return arr;
}

static void validateOptionalHourlyArray(const Object& dayObj, View key) {
    auto raw = dayObj.TryLookup(key);
    if (!raw || raw.ValueType() == JsonValueType::Null) return;
    require(raw.ValueType() == JsonValueType::Array, L"分时时长异常");
    auto arr = raw.GetArray();
    require(arr.Size() <= tracking_hourly::kHoursPerDay, L"分时时长异常");
    for (uint32_t i = 0; i < arr.Size(); ++i) {
        auto elem = arr.GetAt(i);
        require(elem && elem.ValueType() == JsonValueType::Number &&
                tracking_hourly::isValidHourlyBucketValue(elem.GetNumber()),
                L"分时时长异常");
    }
}

void Statistics::load(const Path& directory,View today) {
    date = today;
    error.clear();
    screen = Object{};
    focus = Object{};
    screenDirty = false;
    focusDirty = false;
    if (directory.empty()) {
        screenFile.clear();
        focusFile.clear();
        return;
    }
    auto read = [&](Path& file,Object& data,bool isScreen) {
        try {
            if (!std::filesystem::exists(file)) return;
            auto saved = Object::Parse(readJson(file));
            for (auto item : saved) {
                parseDate(item.Key(),L"00:00");
                if (isScreen) {
                    auto day = item.Value().GetObject();
                    require(day.GetNamedNumber(L"activeMs")>=0 && day.GetNamedNumber(L"observedMs")>=day.GetNamedNumber(L"activeMs"),L"用机时长异常");
                    validateOptionalHourlyArray(day, L"hourlyActive");
                    validateOptionalHourlyArray(day, L"hourlyFocus");
                } else require(item.Value().GetNumber()>=0,L"专注时长异常");
            }
            data = saved;
        } catch (...) {
            error = file.filename().wstring()+L" 读取失败，原文件已保留";
            file.clear();
        }
    };
    screenFile = directory/L"screen-time.json";
    focusFile = directory/L"focus-stats.json";
    read(screenFile,screen,true);
    read(focusFile,focus,false);
}

void Statistics::record(View today,double sinceMidnight,double observed,bool present,double focused) {
    auto ensureDay = [&](View key) -> Object {
        auto item = screen.GetNamedObject(key,Object{});
        if (!screen.HasKey(key)) {
            item.SetNamedValue(L"observedMs", num(0));
            item.SetNamedValue(L"activeMs", num(0));
            screen.SetNamedValue(key,item);
        }
        return item;
    };
    auto add = [&](View key,double amount,double endMs) {
        if (amount<=0) return;
        auto item = ensureDay(key);
        item.SetNamedValue(L"observedMs",num(item.GetNamedNumber(L"observedMs",0)+amount));
        item.SetNamedValue(L"activeMs",num(item.GetNamedNumber(L"activeMs",0)+(present ? amount : 0)));
        if (present) {
            auto buckets = readHourlyBuckets(item, L"hourlyActive");
            tracking_hourly::addIntervalToHourlyBuckets(endMs, amount, buckets, nullptr);
            item.SetNamedValue(L"hourlyActive", hourlyBucketsToJson(buckets));
        }
        screenDirty = true;
    };
    Text prevDayKey;
    if (date!=today || screen.Size()>35) {
        auto day = floor<days>(parseDate(today,L"00:00"));
        if (date==dayKey(day-days(1))) {
            prevDayKey = date;
            add(date,observed-sinceMidnight,tracking_hourly::kMsPerDay);
            observed = std::min(observed,sinceMidnight);
        }
        date = today;
        auto oldest = dayKey(day-days(34));
        std::vector<Text> expired;
        for (auto pair : screen) if (pair.Key()<oldest || pair.Key()>date) expired.emplace_back(pair.Key());
        for (auto& key : expired) screen.Remove(key);
        screenDirty |= !expired.empty();
    }
    add(today,observed,sinceMidnight);
    if (focused>0) {
        focus.SetNamedValue(date,num(focus.GetNamedNumber(date,0)+focused));
        focusDirty = true;
        auto todayObj = ensureDay(date);
        auto todayFocusBuckets = readHourlyBuckets(todayObj, L"hourlyFocus");
        tracking_hourly::HourlyBuckets prevFocusBuckets{};
        const bool hasPrev = !prevDayKey.empty() && screen.HasKey(prevDayKey);
        if (hasPrev) {
            prevFocusBuckets = readHourlyBuckets(screen.GetNamedObject(prevDayKey), L"hourlyFocus");
        }
        tracking_hourly::addIntervalToHourlyBuckets(
            sinceMidnight, focused, todayFocusBuckets, hasPrev ? &prevFocusBuckets : nullptr);
        todayObj.SetNamedValue(L"hourlyFocus", hourlyBucketsToJson(todayFocusBuckets));
        if (hasPrev) {
            screen.GetNamedObject(prevDayKey).SetNamedValue(L"hourlyFocus", hourlyBucketsToJson(prevFocusBuckets));
        }
        screenDirty = true;
    }
}

void Statistics::sample(View today,ULONGLONG elapsed,ULONGLONG unbiased,bool sessionLocked,double focused) {
    auto observed = awake && elapsed<=90000 && unbiased>=awake ? std::min(elapsed,unbiased-awake) : 0;
    LASTINPUTINFO input{sizeof(input)};
    bool present = !sessionLocked && !locked && GetLastInputInfo(&input) && GetTickCount()-input.dwTime<300000;
    awake = unbiased;
    locked = sessionLocked;
    SYSTEMTIME time{};
    GetLocalTime(&time);
    record(today,((time.wHour*60.+time.wMinute)*60+time.wSecond)*1000+time.wMilliseconds,static_cast<double>(observed),present,focused);
}

void Statistics::snapshot(const Object& state) const {
    Object active, stats;
    Array screenWeek, focusWeek;
    auto day = floor<days>(parseDate(date,L"00:00"));
    for (int index=6; index>=0; --index) {
        auto key = dayKey(day-days(index));
        if (screen.HasKey(key)) screenWeek.Append(screen.GetNamedObject(key).Lookup(L"activeMs"));
        else screenWeek.Append(nil());
        focusWeek.Append(num(focus.GetNamedNumber(key,0)));
    }
    auto today = screen.GetNamedObject(date,Object{});
    active.SetNamedValue(L"todayMs",num(today.GetNamedNumber(L"activeMs",0)));
    active.SetNamedValue(L"todayObservedMs",num(today.GetNamedNumber(L"observedMs",0)));
    active.SetNamedValue(L"yesterdayMs",screenWeek.GetAt(5));
    active.SetNamedValue(L"week",screenWeek);
    active.SetNamedValue(L"hourlyActive", hourlyBucketsToJson(readHourlyBuckets(today, L"hourlyActive")));
    active.SetNamedValue(L"hourlyFocus", hourlyBucketsToJson(readHourlyBuckets(today, L"hourlyFocus")));
    active.SetNamedValue(L"recording",flag(true));
    active.SetNamedValue(L"definition",str(L"点屿运行期间，解锁且最近 5 分钟有操作的时间；不含锁屏与休眠"));
    stats.SetNamedValue(L"todayMs",focusWeek.GetAt(6));
    stats.SetNamedValue(L"week",focusWeek);
    state.SetNamedValue(L"screenTime",active);
    state.SetNamedValue(L"focusStats",stats);
}

void Statistics::flush() {
    if (screenDirty) { saveJson(screenFile,screen); screenDirty = false; }
    if (focusDirty) { saveJson(focusFile,focus); focusDirty = false; }
}
}
