#include "tracking.h"

namespace island {
static bool samePath(const Text& left, const Text& right) {
    return CompareStringOrdinal(Path(left).make_preferred().c_str(), -1, Path(right).make_preferred().c_str(), -1,
                                TRUE) == CSTR_EQUAL;
}

static void validateRule(const Object& rule) {
    auto file = Path(clean(field(rule, L"executablePath"), 260));
    require(file.is_absolute() && !_wcsicmp(file.extension().c_str(), L".exe"), L"请选择一个 .exe 程序");
    require(!clean(field(rule, L"name"), 60).empty() && !clean(field(rule, L"message"), 200).empty(),
            L"请填写规则名称和提醒内容");
    auto trigger = field(rule, L"trigger");
    require(trigger == L"enter" || trigger == L"foregroundDaily", L"触发方式无效");
    auto cooldown = integer(rule, L"cooldownMinutes", 0, 5, 60);
    require(cooldown == 5 || cooldown == 15 || cooldown == 30 || cooldown == 60, L"冷却时间无效");
    require(integer(rule, L"thresholdMinutes", 0, 10, 240) > 0, L"累计时长无效");
    auto stamp = field(rule, L"lastFired");
    if (!stamp.empty()) parseDate(stamp.substr(0, 10), stamp.substr(11));
    if (!rule.HasKey(L"enabled")) rule.SetNamedValue(L"enabled", flag(false));
    rule.GetNamedBoolean(L"enabled");
    rule.SetNamedValue(L"revision", num(integer(rule, L"revision", 0, 0, UINT_MAX)));
}

void Rules::load(const Path& directory, View today) {
    date = today;
    if (directory.empty()) return;
    rules.load(directory / L"rules.json", 32, validateRule);
    usageFile = directory / L"usage.json";
    try {
        if (!std::filesystem::exists(usageFile)) return;
        auto saved = Object::Parse(readJson(usageFile));
        auto counters = saved.GetNamedObject(L"rules");
        for (auto pair : counters) {
            auto record = pair.Value().GetObject();
            for (auto name : {L"accumulatedMs", L"snoozeTargetMs"})
                require(record.GetNamedNumber(name, 0) >= 0, L"应用时长无效");
        }
        if (saved.GetNamedString(L"date") == today) usage = counters;
    } catch (...) {
        rules.error = L"usage.json 读取失败，原文件已保留";
        usageFile.clear();
    }
    invalidate();
}

void Rules::resetDay(View today) {
    date = today;
    usage.Clear();
    dirty = true;
    stop();
    invalidate();
}

void Rules::flush() {
    if (!dirty) return;
    Object saved;
    saved.SetNamedValue(L"date", str(date));
    saved.SetNamedValue(L"rules", usage);
    saveJson(usageFile, saved);
    dirty = false;
}

Array Rules::list() const {
    if (cachedList_ && cachedRevision_ == revision_ && cachedDate_ == date) return cachedList_;
    auto result = Array::Parse(rules.items.Stringify());
    for (auto item : result) {
        auto rule = item.GetObject();
        auto record = usage.GetNamedObject(field(rule, L"id"), Object{});
        rule.SetNamedValue(L"todayMs", num(record.GetNamedNumber(L"accumulatedMs", 0)));
        rule.SetNamedValue(L"snoozeTargetMs", num(record.GetNamedNumber(L"snoozeTargetMs", 0)));
        rule.SetNamedValue(L"firedToday", flag(field(record, L"firedDate") == date));
        rule.SetNamedValue(L"disabledToday", flag(field(rule, L"disabledDate") == date));
    }
    cachedList_ = result;
    cachedRevision_ = revision_;
    cachedDate_ = date;
    ++listRebuilds_;
    return cachedList_;
}

void Rules::operate(View command, const Object& value, const Object& response) {
    require(rules.error.empty(), L"规则文件异常，已保留原文件");
    auto next = Array::Parse(rules.items.Stringify());
    auto counters = Object::Parse(usage.Stringify());
    auto id = field(value, L"id");
    if (command == L"appRuleClearUsage")
        counters.Clear();
    else {
        bool add = id.empty() && command == L"appRuleSave";
        auto index = locate(next, id);
        require(add || index < next.Size(), L"应用提醒规则不存在");
        if (add) {
            require(next.Size() < 32, L"最多保存 32 条应用提醒规则");
            id = uniqueId(L"rule-");
            next.Append(Object{});
        }
        auto rule = next.GetObjectAt(index);
        double revision = rule.GetNamedNumber(L"revision", 0);
        require(add || value.GetNamedNumber(L"revision", revision) == revision, L"规则已变化，请刷新后重试");
        rule.SetNamedValue(L"revision", num(revision + 1));
        if (command == L"appRuleSave") {
            auto path = clean(field(value, L"executablePath"), 260);
            auto trigger = field(value, L"trigger", L"enter");
            if (add || !samePath(field(rule, L"executablePath"), path) || field(rule, L"trigger") != trigger) {
                rule.SetNamedValue(L"lastFired", nil());
                rule.SetNamedValue(L"disabledDate", nil());
                if (counters.HasKey(id)) counters.Remove(id);
            }
            rule.SetNamedValue(L"id", str(id));
            rule.SetNamedValue(L"name", str(clean(field(value, L"name"), 60)));
            rule.SetNamedValue(L"message", str(clean(field(value, L"message"), 200)));
            rule.SetNamedValue(L"executablePath", str(path));
            rule.SetNamedValue(L"trigger", str(trigger));
            rule.SetNamedValue(L"enabled", flag(value.GetNamedBoolean(L"enabled", true)));
            rule.SetNamedValue(L"cooldownMinutes", num(integer(value, L"cooldownMinutes", 30, 5, 60)));
            rule.SetNamedValue(L"thresholdMinutes", num(integer(value, L"thresholdMinutes", 60, 10, 240)));
            validateRule(rule);
            response.SetNamedValue(L"id", str(id));
        } else {
            auto action = field(value, L"action");
            if (action == L"delete") {
                next.RemoveAt(index);
                if (counters.HasKey(id)) counters.Remove(id);
            } else if (action == L"enable" || action == L"disable")
                rule.SetNamedValue(L"enabled", flag(action == L"enable"));
            else if (action == L"disableToday" && field(rule, L"trigger") == L"enter")
                rule.SetNamedValue(L"disabledDate", str(date));
            else if (action == L"snoozeForeground10" && field(rule, L"trigger") == L"foregroundDaily") {
                auto record = counters.GetNamedObject(id, Object{});
                record.SetNamedValue(L"snoozeTargetMs", num(record.GetNamedNumber(L"accumulatedMs", 0) + 600000));
                record.SetNamedValue(L"firedDate", nil());
                counters.SetNamedValue(id, record);
            } else
                throw L"不支持的规则操作";
        }
    }
    auto previous = rules.items;
    if (command != L"appRuleClearUsage") rules.commit(next);
    if (counters.Stringify() != usage.Stringify() || command == L"appRuleClearUsage") {
        std::swap(usage, counters);
        dirty = true;
        try {
            flush();
        } catch (...) {
            std::swap(usage, counters);
            if (command != L"appRuleClearUsage") rules.commit(previous);
            throw;
        }
    }
    std::erase_if(alerts, [&](auto& card) { return id.empty() || card.id == id; });
    invalidate();
    response.SetNamedValue(L"rules", list());
}

void Rules::sample(const Tasks& clock, Text path, double elapsed, bool entry, bool daily, bool allowed) {
    bool listChanged = false;
    if (date != clock.today) {
        usage.Clear();
        date = clock.today;
        dirty = true;
        alerts.clear();
        elapsed = 0;
        listChanged = true;
    }
    bool entered = !samePath(path, current);
    if (entered) {
        ++segment;
        current = std::move(path);
    }
    allowed &= monitoring;
    monitoring = true;
    if (!allowed) alerts.clear();
    if (!allowed || current.empty() || !rules.error.empty()) {
        if (listChanged) invalidate();
        return;
    }
    bool persist = false;
    for (auto item : rules.items) {
        auto rule = item.GetObject();
        if (!rule.GetNamedBoolean(L"enabled") || !samePath(current, field(rule, L"executablePath")) ||
            field(rule, L"disabledDate") == date)
            continue;
        auto id = field(rule, L"id");
        if (field(rule, L"trigger") == L"enter") {
            if (!entry || !entered) continue;
            auto stamp = field(rule, L"lastFired");
            if (!stamp.empty()) {
                auto diff = (parseDate(date, clock.now) - parseDate(stamp.substr(0, 10), stamp.substr(11))).count();
                if (diff < 0) {
                    rule.SetNamedValue(L"lastFired", str(date + L" " + clock.now));
                    persist = true;
                }
                if (static_cast<double>(diff) < rule.GetNamedNumber(L"cooldownMinutes")) continue;
            }
            rule.SetNamedValue(L"lastFired", str(date + L" " + clock.now));
            persist = true;
        } else {
            if (!daily || entered) continue;
            auto record = usage.GetNamedObject(id, Object{});
            auto amount = record.GetNamedNumber(L"accumulatedMs", 0) + elapsed;
            record.SetNamedValue(L"accumulatedMs", num(amount));
            if (!usage.HasKey(id)) usage.SetNamedValue(id, record);
            dirty = true;
            listChanged = true;
            if (field(record, L"firedDate") == date ||
                amount < std::max(rule.GetNamedNumber(L"thresholdMinutes") * 60000,
                                  record.GetNamedNumber(L"snoozeTargetMs", 0)))
                continue;
            record.SetNamedValue(L"firedDate", str(date));
        }
        Activity card;
        card.card = Card::notice;
        card.id = id;
        card.title = field(rule, L"name");
        card.detail = field(rule, L"message");
        card.value = clock.now;
        if (alerts.size() < 32) alerts.push_back(std::move(card));
    }
    if (persist) {
        rules.commit(rules.items);
        listChanged = true;
    }
    if (listChanged) invalidate();
    if (!alerts.empty()) flush();
}

Object Rules::foreground() const {
    Object info;
    info.SetNamedValue(L"path", current.empty() ? nil() : str(current));
    info.SetNamedValue(L"name", str(Path(current).filename().wstring()));
    info.SetNamedValue(L"unreadable", flag(unreadable));
    info.SetNamedValue(L"segment", num(segment));
    return info;
}

void Rules::stop() {
    current.clear();
    alerts.clear();
    monitoring = unreadable = false;
    nextPoll = lastAwake = 0;
}

void Rules::poll(const Tasks& clock, ULONGLONG awake, bool entry, bool daily, bool allowed) {
    if (!entry && !daily) {
        if (monitoring) stop();
        return;
    }
    if (awake < nextPoll) return;
    nextPoll = awake + 400;
    DWORD pid{};
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    unreadable = false;
    Text path;
    if (pid && pid != GetCurrentProcessId()) {
        Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        wchar_t buffer[32768]{};
        DWORD size = ARRAYSIZE(buffer);
        if (process.value && QueryFullProcessImageNameW(process.value, 0, buffer, &size))
            path.assign(buffer, size);
        else
            unreadable = true;
    }
    auto delta = lastAwake ? std::min<ULONGLONG>(awake - lastAwake, 2000) : 0;
    lastAwake = awake;
    sample(clock, std::move(path), static_cast<double>(delta), entry, daily, allowed);
}
} // namespace island
