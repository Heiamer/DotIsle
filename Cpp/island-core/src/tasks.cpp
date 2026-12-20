#include "store.h"

namespace island {
using namespace std::chrono;

sys_time<CivilMinute> parseDate(View date, View clock) {
    auto part = [](View digits) {
        unsigned number = 0;
        for (auto digit : digits) {
            require(digit >= L'0' && digit <= L'9', L"日期时间无效");
            number = number * 10 + digit - L'0';
        }
        return number;
    };
    require(date.size() == 10 && date[4] == L'-' && date[7] == L'-' && clock.size() == 5 && clock[2] == L':',
            L"日期时间格式错误");
    auto calendar =
        year(static_cast<int>(part(date.substr(0, 4)))) / month(part(date.substr(5, 2))) / day(part(date.substr(8)));
    auto hour = part(clock.substr(0, 2)), minute = part(clock.substr(3));
    require(calendar.ok() && calendar.year() >= year(1900) && hour < 24 && minute < 60, L"日期时间无效");
    return sys_time<CivilMinute>(sys_days(calendar)) + hours(hour) + minutes(minute);
}

static void validate(const Object& item) {
    require(!clean(field(item, L"title"), 120, true).empty(), L"请填写待办题目");
    clean(field(item, L"content"), 2048, true);
    auto date = field(item, L"date");
    auto clock = field(item, L"time");
    if (!date.empty() || !clock.empty()) {
        if (clock.empty())
            parseDate(date, L"00:00");
        else
            parseDate(date, clock);
    }
    auto snooze = field(item, L"snoozeUntil");
    if (!snooze.empty()) {
        require(snooze.size() == 16 && snooze[10] == L' ', L"稍后提醒时间无效");
        parseDate(snooze.substr(0, 10), snooze.substr(11));
    }
    auto color = field(item, L"color", L"#F3D79B");
    require(color.size() == 7 && color[0] == L'#' &&
                color.find_first_not_of(L"0123456789abcdefABCDEF", 1) == Text::npos,
            L"待办颜色格式无效");
    item.GetNamedBoolean(L"completed");
    item.GetNamedBoolean(L"daily");
}

static bool completed(const Object& item, View date) {
    return item.GetNamedBoolean(L"completed") &&
           (!item.GetNamedBoolean(L"daily") || field(item, L"completedDate") == date);
}

void Tasks::quick(View command, const Object& value, const Object& response) {
    auto tick = GetTickCount64();
    while (!drafts.empty() && drafts.front().expiry <= tick)
        drafts.pop_front();
    if (command == L"quickReminderCommit") {
        auto request = clean(field(value, L"clientRequestId"), 120);
        require(!request.empty(), L"缺少提交标识");
        for (auto& [previous, id] : commits) {
            if (previous != request) continue;
            response.SetNamedValue(L"id", str(id));
            response.SetNamedValue(L"todos", list());
            return;
        }
        auto draft = std::ranges::find(drafts, field(value, L"previewToken"), &Draft::token);
        require(draft != drafts.end(), L"预览已过期，请重新解析");
        require(field(draft->fields, L"date") + field(draft->fields, L"time") > today + now,
                L"提醒时间已到，请重新解析");
        operate(L"todoSave", draft->fields, response);
        drafts.erase(draft);
        commits.emplace_back(request, field(response, L"id"));
        if (commits.size() > 32) commits.pop_front();
        response.SetNamedValue(L"message", str(L"已创建提醒"));
        return;
    }
    auto input = clean(field(value, L"text"), 512);
    Text date, clock;
    auto digits = input.find_first_not_of(L"0123456789");
    if (digits > 0 && digits != Text::npos &&
        (input.substr(digits, 3) == L"分钟后" || input.substr(digits, 3) == L"小时后")) {
        require(digits <= 5, L"相对提醒最多 7 天");
        auto amount = std::stoi(input.substr(0, digits)) * (input[digits] == L'小' ? 60 : 1);
        require(amount >= 1 && amount <= 10080, L"相对提醒最多 7 天");
        auto stamp = std::format(L"{:%F %R}", parseDate(today, now) + minutes(amount));
        date = stamp.substr(0, 10);
        clock = stamp.substr(11);
        input.erase(0, digits + 3);
    } else {
        if (input.starts_with(L"今天") || input.starts_with(L"明天")) {
            date = input[0] == L'今' ? today : std::format(L"{:%F}", parseDate(today, now) + days(1));
            input.erase(0, 2);
        } else {
            require(input.size() > 10 && input[4] == L'-' && input[7] == L'-',
                    L"可用：N分钟后 / N小时后 / 今天H:mm / 明天H:mm / YYYY-MM-DD H:mm");
            date = input.substr(0, 10);
            input = clean(input.substr(10), 512);
        }
        auto colon = input.find(L':');
        require(colon == 1 || colon == 2, L"时间请使用 24 小时制");
        clock = (colon == 1 ? L"0" : L"") + input.substr(0, colon + 3);
        require(parseDate(date, clock) > parseDate(today, now), L"提醒时间已经过去");
        input.erase(0, colon + 3);
    }
    auto title = clean(input, 120);
    require(!title.empty(), L"请补充提醒标题");
    Object fields;
    fields.SetNamedValue(L"title", str(title));
    fields.SetNamedValue(L"date", str(date));
    fields.SetNamedValue(L"time", str(clock));
    auto token = uniqueId(L"qr-");
    drafts.push_back({token, fields, tick + 120000});
    if (drafts.size() > 8) drafts.pop_front();
    for (auto pair : fields)
        response.SetNamedValue(pair.Key(), pair.Value());
    response.SetNamedValue(L"previewToken", str(token));
    response.SetNamedValue(L"minutePrecision", flag(true));
    response.SetNamedValue(L"expiresAt", num(static_cast<double>(system_clock::to_time_t(system_clock::now())) + 120));
    response.SetNamedValue(L"message", str(L"将在 " + date + L" " + clock + L" 提醒"));
}

void Tasks::load(const Path& path) {
    refresh();
    todos.load(path.empty() ? path : path / L"todos.json", 256, validate);
    invalidate();
}

bool Tasks::refresh() {
    SYSTEMTIME local{};
    GetLocalTime(&local);
    auto clock = std::format(L"{:02}:{:02}", local.wHour, local.wMinute);
    auto date = std::format(L"{:04}-{:02}-{:02}", local.wYear, local.wMonth, local.wDay);
    if (now == clock && today == date) return false;
    bool dayChanged = today != date;
    now = clock;
    today = date;
    if (dayChanged) invalidate();
    return true;
}

Array Tasks::list() const {
    if (cachedList_ && cachedRevision_ == revision_ && cachedToday_ == today) return cachedList_;
    auto result = Array::Parse(todos.items.Stringify());
    for (auto item : result) {
        auto task = item.GetObject();
        task.SetNamedValue(L"completed", flag(completed(task, today)));
    }
    cachedList_ = result;
    cachedRevision_ = revision_;
    cachedToday_ = today;
    ++listRebuilds_;
    return cachedList_;
}

bool Tasks::present(Activity& card, View preferred) const {
    Object first{nullptr};
    unsigned pending = 0, doneCount = 0, totalCount = 0;
    std::vector<TodoRow> rows;
    for (auto entry : todos.items) {
        auto task = entry.GetObject();
        ++totalCount;
        if (completed(task, today)) {
            ++doneCount;
            continue;
        }
        auto id = field(task, L"id");
        auto title = field(task, L"title");
        auto clock = field(task, L"time");
        auto until = field(task, L"snoozeUntil");
        if (!until.empty() && until.size() >= 16) clock = until.substr(11);
        if (!first || id == preferred) first = task;
        if (rows.size() < 12) {
            if (id == preferred)
                rows.insert(rows.begin(), TodoRow{id, title, clock});
            else
                rows.push_back(TodoRow{id, title, clock});
        }
        ++pending;
    }
    if (!first) return false;
    card.card = Card::todo;
    card.id = field(first, L"id");
    card.title = field(first, L"title");
    card.value = field(first, L"time");
    auto date = field(first, L"date");
    auto until = field(first, L"snoozeUntil");
    if (!until.empty()) {
        date = until.substr(0, 10);
        card.value = until.substr(11);
    }
    card.detail = (first.GetNamedBoolean(L"daily") ? L"每天"
                   : date == today                 ? L"今天"
                                                   : date) +
                  L" · " + std::to_wstring(pending) + L" 项待办";
    card.primary = L"todoComplete";
    card.auxiliary = L"todoSnooze";
    card.todoRows = std::move(rows);
    card.todoDoneCount = doneCount;
    card.todoTotalCount = totalCount;
    return true;
}

void Tasks::operate(View command, const Object& value, const Object& response) {
    auto next = Array::Parse(todos.items.Stringify());
    auto id = field(value, L"id");
    require(validId(id), L"待办标识无效");
    auto index = locate(next, id);
    bool restore = command == L"todoRestore";
    if (command == L"todoSave" || restore) {
        if (restore) require(!id.empty() && index == next.Size(), L"待办已存在或标识无效");
        if (index == next.Size()) {
            require(next.Size() < 256, L"最多保存 256 条待办");
            if (id.empty()) id = uniqueId(L"todo-");
            next.Append(
                restore
                    ? value
                    : Object::Parse(
                          LR"({"completed":false,"completedDate":null,"lastRemindedDate":null,"snoozeUntil":null})"));
        }
        auto task = next.GetObjectAt(index);
        auto date = clean(field(value, L"date"), 10), clock = clean(field(value, L"time"), 5);
        if (date.empty()) date = today;
        bool daily = value.GetNamedBoolean(L"daily", false);
        if (field(task, L"date") != date || field(task, L"time") != clock ||
            task.GetNamedBoolean(L"daily", false) != daily) {
            task.SetNamedValue(L"snoozeUntil", nil());
            task.SetNamedValue(L"lastRemindedDate", nil());
        }
        task.SetNamedValue(L"id", str(id));
        task.SetNamedValue(L"title", str(clean(field(value, L"title"), 120, true)));
        task.SetNamedValue(L"content", str(clean(field(value, L"content"), 2048, true)));
        task.SetNamedValue(L"daily", flag(daily));
        task.SetNamedValue(L"date", str(date));
        task.SetNamedValue(L"time", str(clock));
        auto color = field(value, L"color", L"#F3D79B");
        for (auto& unit : color)
            unit = towupper(unit);
        task.SetNamedValue(L"color", str(color));
        validate(task);
        response.SetNamedValue(L"id", str(id));
    } else {
        require(index < next.Size(), L"待办不存在");
        auto task = next.GetObjectAt(index);
        if (command == L"todoDelete")
            next.RemoveAt(index);
        else if (command == L"todoComplete") {
            bool done = value.GetNamedBoolean(L"completed", true);
            task.SetNamedValue(L"completed", flag(done));
            task.SetNamedValue(L"completedDate", done ? str(today) : nil());
            task.SetNamedValue(L"snoozeUntil", nil());
        } else {
            auto delay = value.GetNamedNumber(L"minutes", 0);
            require(command == L"todoSnooze" && (delay == 10 || delay == 60) && !completed(task, today),
                    L"无法推迟提醒");
            auto date = field(task, L"date"), clock = field(task, L"time"), until = field(task, L"snoozeUntil");
            if (task.GetNamedBoolean(L"daily")) date = std::max(date, today);
            if (!until.empty()) {
                date = until.substr(0, 10);
                clock = until.substr(11);
            }
            auto baseTime = parseDate(today, now);
            if (!date.empty()) {
                baseTime = std::max(parseDate(date, clock.empty() ? L"00:00" : clock), baseTime);
            }
            auto nextTime = baseTime + minutes(static_cast<int>(delay));
            require(nextTime < sys_days(year(10000) / January / 1), L"超出日期范围");
            task.SetNamedValue(L"snoozeUntil", str(std::format(L"{:%F %R}", nextTime)));
            task.SetNamedValue(L"lastRemindedDate", str(today));
        }
    }
    todos.commit(next);
    invalidate();
    response.SetNamedValue(L"todos", list());
}

Text Tasks::poll() {
    for (unsigned index = 0; index < todos.items.Size(); ++index) {
        auto task = todos.items.GetObjectAt(index);
        if (completed(task, today)) continue;
        auto date = field(task, L"date"), clock = field(task, L"time");
        auto until = field(task, L"snoozeUntil"), reminded = field(task, L"lastRemindedDate");
        if (until.empty() && clock.empty()) continue;
        bool daily = task.GetNamedBoolean(L"daily");
        if (!until.empty() ? until > today + L" " + now
                           : date > today || (daily ? clock > now || reminded == today
                                                    : !reminded.empty() || (date == today && clock > now)))
            continue;
        auto next = Array::Parse(todos.items.Stringify());
        auto due = next.GetObjectAt(index);
        due.SetNamedValue(L"snoozeUntil", nil());
        if (until.empty() || (daily && date <= today && clock <= now))
            due.SetNamedValue(L"lastRemindedDate", str(today));
        todos.commit(next);
        invalidate();
        return field(due, L"id");
    }
    return {};
}
} // namespace island
