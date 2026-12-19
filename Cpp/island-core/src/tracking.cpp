#include "tracking.h"

namespace island {
using namespace std::chrono;

static Text dayKey(sys_days day) {
    return std::format(L"{:%Y-%m-%d}", year_month_day(day));
}

void Statistics::load(const Path& directory, View today) {
    date = today;
    if (directory.empty()) return;
    auto read = [&](Path& file, Object& data, bool isScreen) {
        try {
            if (!std::filesystem::exists(file)) return;
            auto saved = Object::Parse(readJson(file));
            for (auto item : saved) {
                parseDate(item.Key(), L"00:00");
                if (isScreen) {
                    auto day = item.Value().GetObject();
                    require(day.GetNamedNumber(L"activeMs") >= 0 &&
                                day.GetNamedNumber(L"observedMs") >= day.GetNamedNumber(L"activeMs"),
                            L"用机时长异常");
                } else
                    require(item.Value().GetNumber() >= 0, L"专注时长异常");
            }
            data = saved;
        } catch (...) {
            error = file.filename().wstring() + L" 读取失败，原文件已保留";
            file.clear();
        }
    };
    screenFile = directory / L"screen-time.json";
    focusFile = directory / L"focus-stats.json";
    read(screenFile, screen, true);
    read(focusFile, focus, false);
}

void Statistics::record(View today, double sinceMidnight, double observed, bool present, double focused) {
    auto add = [&](View key, double amount) {
        if (amount <= 0) return;
        auto item = screen.GetNamedObject(key, Object{});
        item.SetNamedValue(L"observedMs", num(item.GetNamedNumber(L"observedMs", 0) + amount));
        item.SetNamedValue(L"activeMs", num(item.GetNamedNumber(L"activeMs", 0) + (present ? amount : 0)));
        if (!screen.HasKey(key)) screen.SetNamedValue(key, item);
        screenDirty = true;
    };
    if (date != today || screen.Size() > 35) {
        auto day = floor<days>(parseDate(today, L"00:00"));
        if (date == dayKey(day - days(1))) {
            add(date, observed - sinceMidnight);
            observed = std::min(observed, sinceMidnight);
        }
        date = today;
        auto oldest = dayKey(day - days(34));
        std::vector<Text> expired;
        for (auto pair : screen)
            if (pair.Key() < oldest || pair.Key() > date) expired.emplace_back(pair.Key());
        for (auto& key : expired)
            screen.Remove(key);
        screenDirty |= !expired.empty();
    }
    add(today, observed);
    if (focused > 0) {
        focus.SetNamedValue(date, num(focus.GetNamedNumber(date, 0) + focused));
        focusDirty = true;
    }
}

void Statistics::sample(View today, ULONGLONG elapsed, ULONGLONG unbiased, bool sessionLocked, double focused) {
    auto observed = awake && elapsed <= 90000 && unbiased >= awake ? std::min(elapsed, unbiased - awake) : 0;
    LASTINPUTINFO input{sizeof(input)};
    bool present = !sessionLocked && !locked && GetLastInputInfo(&input) && GetTickCount() - input.dwTime < 300000;
    awake = unbiased;
    locked = sessionLocked;
    SYSTEMTIME time{};
    GetLocalTime(&time);
    record(today, ((time.wHour * 60. + time.wMinute) * 60 + time.wSecond) * 1000 + time.wMilliseconds,
           static_cast<double>(observed), present, focused);
}

void Statistics::snapshot(const Object& state) const {
    Object active, stats;
    Array screenWeek, focusWeek;
    auto day = floor<days>(parseDate(date, L"00:00"));
    for (int index = 6; index >= 0; --index) {
        auto key = dayKey(day - days(index));
        if (screen.HasKey(key))
            screenWeek.Append(screen.GetNamedObject(key).Lookup(L"activeMs"));
        else
            screenWeek.Append(nil());
        focusWeek.Append(num(focus.GetNamedNumber(key, 0)));
    }
    auto today = screen.GetNamedObject(date, Object{});
    active.SetNamedValue(L"todayMs", num(today.GetNamedNumber(L"activeMs", 0)));
    active.SetNamedValue(L"todayObservedMs", num(today.GetNamedNumber(L"observedMs", 0)));
    active.SetNamedValue(L"yesterdayMs", screenWeek.GetAt(5));
    active.SetNamedValue(L"week", screenWeek);
    active.SetNamedValue(L"recording", flag(true));
    active.SetNamedValue(L"definition", str(L"点屿运行期间，解锁且最近 5 分钟有操作的时间；不含锁屏与休眠"));
    stats.SetNamedValue(L"todayMs", focusWeek.GetAt(6));
    stats.SetNamedValue(L"week", focusWeek);
    state.SetNamedValue(L"screenTime", active);
    state.SetNamedValue(L"focusStats", stats);
}

void Statistics::flush() {
    if (screenDirty) {
        saveJson(screenFile, screen);
        screenDirty = false;
    }
    if (focusDirty) {
        saveJson(focusFile, focus);
        focusDirty = false;
    }
}
} // namespace island
