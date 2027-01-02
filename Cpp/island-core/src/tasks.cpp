#include "store.h"
#include "quick_reminder_parser.h"

namespace island {
using namespace std::chrono;

sys_time<CivilMinute> parseDate(View date,View clock) {
    auto part = [](View digits) {
        unsigned number = 0;
        for (auto digit : digits) {
            require(digit>=L'0' && digit<=L'9',L"日期时间无效");
            number = number*10+digit-L'0';
        }
        return number;
    };
    require(date.size()==10 && date[4]==L'-' && date[7]==L'-' && clock.size()==5 && clock[2]==L':',L"日期时间格式错误");
    auto calendar = year(static_cast<int>(part(date.substr(0,4))))/month(part(date.substr(5,2)))/day(part(date.substr(8)));
    auto hour = part(clock.substr(0,2)), minute = part(clock.substr(3));
    require(calendar.ok() && calendar.year()>=year(1900) && hour<24 && minute<60,L"日期时间无效");
    return sys_time<CivilMinute>(sys_days(calendar))+hours(hour)+minutes(minute);
}

static void validate(const Object& item) {
    require(!clean(field(item,L"title"),120,true).empty(),L"请填写待办题目");
    clean(field(item,L"content"),2048,true);
    auto date = field(item,L"date");
    auto clock = field(item,L"time");
    if (!date.empty() || !clock.empty()) {
        if (clock.empty()) parseDate(date,L"00:00");
        else parseDate(date,clock);
    }
    auto snooze = field(item,L"snoozeUntil");
    if (!snooze.empty()) {
        require(snooze.size()==16 && snooze[10]==L' ',L"稍后提醒时间无效");
        parseDate(snooze.substr(0,10),snooze.substr(11));
    }
    auto color = field(item,L"color",L"#F3D79B");
    require(color.size()==7 && color[0]==L'#' && color.find_first_not_of(L"0123456789abcdefABCDEF",1)==Text::npos,L"待办颜色格式无效");
    item.GetNamedBoolean(L"completed");
    item.GetNamedBoolean(L"daily");
}

static bool completed(const Object& item,View date) {
    return item.GetNamedBoolean(L"completed") && (!item.GetNamedBoolean(L"daily") || field(item,L"completedDate")==date);
}

void Tasks::quick(View command,const Object& value,const Object& response,bool workbench) {
    auto tick = GetTickCount64();
    std::erase_if(drafts,[&](const auto& draft) { return draft.expiry<=tick; });
    if (command==L"quickReminderCommit") {
        auto request = clean(field(value,L"clientRequestId"),120);
        require(!request.empty(),L"缺少提交标识");
        for (auto& [previous,id,owner] : commits) {
            if (previous!=request || owner!=workbench) continue;
            response.SetNamedValue(L"id",str(id));
            response.SetNamedValue(L"todos",list());
            return;
        }
        auto draft = std::ranges::find_if(drafts,[&](const auto& entry) {
            return entry.token==field(value,L"previewToken") && entry.workbench==workbench;
        });
        require(draft!=drafts.end(),L"预览已过期，请重新解析");
        require(field(draft->fields,L"date")+field(draft->fields,L"time")>today+now,L"提醒时间已到，请重新解析");
        operate(L"todoSave",draft->fields,response);
        drafts.erase(draft);
        commits.push_back({request,field(response,L"id"),workbench});
        if (commits.size()>32) commits.pop_front();
        response.SetNamedValue(L"message",str(L"已创建提醒"));
        return;
    }
    auto input = field(value,L"text");
    auto parsed = quick_reminder::parseQuickReminder(input,today,now);
    require(parsed.ok,parsed.errorLiteral ? parsed.errorLiteral : L"提醒解析失败");
    Text date = std::move(parsed.date);
    Text clock = std::move(parsed.time);
    Text title = std::move(parsed.title);
    Object fields;
    fields.SetNamedValue(L"title",str(title));
    fields.SetNamedValue(L"date",str(date));
    fields.SetNamedValue(L"time",str(clock));
    auto token = uniqueId(L"qr-");
    drafts.push_back({token,fields,tick+120000,workbench});
    if (std::ranges::count(drafts,workbench,&Draft::workbench)>8) {
        drafts.erase(std::ranges::find(drafts,workbench,&Draft::workbench));
    }
    for (auto pair : fields) response.SetNamedValue(pair.Key(),pair.Value());
    response.SetNamedValue(L"previewToken",str(token));
    response.SetNamedValue(L"minutePrecision",flag(true));
    response.SetNamedValue(L"expiresAt",num(static_cast<double>(system_clock::to_time_t(system_clock::now()))+120));
    response.SetNamedValue(L"message",str(L"将在 "+date+L" "+clock+L" 提醒"));
}

void Tasks::clearWorkbenchQuick() {
    std::erase_if(drafts,[](const auto& draft) { return draft.workbench; });
    std::erase_if(commits,[](const auto& commit) { return commit.workbench; });
}

void Tasks::load(const Path& path) {
    drafts.clear();
    commits.clear();
    cachedList = nullptr;
    cachedDocRev = 0;
    refresh();
    todos.load(path.empty() ? path : path/L"todos.json",256,validate);
}

bool Tasks::refresh() {
    SYSTEMTIME local{};
    GetLocalTime(&local);
    auto clock = std::format(L"{:02}:{:02}",local.wHour,local.wMinute);
    auto date = std::format(L"{:04}-{:02}-{:02}",local.wYear,local.wMonth,local.wDay);
    if (now==clock && today==date) return false;
    now = clock;
    today = date;
    return true;
}

Array Tasks::list() const {
    if (cachedList && cachedDocRev == todos.revision && cachedToday == today) {
        return cachedList;
    }
    auto result = Array::Parse(todos.items.Stringify());
    for (auto item : result) {
        auto task = item.GetObject();
        task.SetNamedValue(L"completed",flag(completed(task,today)));
    }
    cachedList = result;
    cachedDocRev = todos.revision;
    cachedToday = today;
    ++listRebuildCount;
    return cachedList;
}

bool Tasks::present(Activity& card, View preferred) const {
    Object first{nullptr};
    unsigned pending = 0, doneCount = 0, totalCount = 0;
    std::vector<TodoRow> rows;
    for (auto entry : todos.items) {
        auto task = entry.GetObject();
        ++totalCount;
        if (completed(task,today)) { ++doneCount; continue; }
        auto id = field(task,L"id");
        auto title = field(task,L"title");
        auto clock = field(task,L"time");
        auto until = field(task,L"snoozeUntil");
        if (!until.empty() && until.size()>=16) clock = until.substr(11);
        if (!first || id==preferred) first=task;
        if (id==preferred) {
            rows.insert(rows.begin(),TodoRow{id,title,clock});
            if (rows.size()>12) rows.pop_back();
        } else if (rows.size()<12) rows.push_back(TodoRow{id,title,clock});
        ++pending;
    }
    if (!first) return false;
    card.card = Card::todo;
    card.id = field(first,L"id");
    card.title = field(first,L"title");
    card.value = field(first,L"time");
    auto date = field(first,L"date");
    auto until = field(first,L"snoozeUntil");
    if (!until.empty()) { date=until.substr(0,10); card.value=until.substr(11); }
    card.detail = (first.GetNamedBoolean(L"daily") ? L"每天" : date==today ? L"今天" : date)+L" · "+std::to_wstring(pending)+L" 项待办";
    card.primary = L"todoComplete";
    card.auxiliary = L"todoSnooze";
    card.todoRows = std::move(rows);
    card.todoDoneCount = doneCount;
    card.todoTotalCount = totalCount;
    return true;
}

void Tasks::operate(View command,const Object& value,const Object& response) {
    auto next = Array::Parse(todos.items.Stringify());
    auto id = field(value,L"id");
    require(validId(id),L"待办标识无效");
    auto index = locate(next,id);
    bool restore = command==L"todoRestore";
    if (command==L"todoSave" || restore) {
        if (restore) require(!id.empty() && index==next.Size(),L"待办已存在或标识无效");
        if (index==next.Size()) {
            require(next.Size()<256,L"最多保存 256 条待办");
            if (id.empty()) id = uniqueId(L"todo-");
            next.Append(restore ? value : Object::Parse(LR"({"completed":false,"completedDate":null,"lastRemindedDate":null,"snoozeUntil":null})"));
        }
        auto task = next.GetObjectAt(index);
        auto date = clean(field(value,L"date"),10), clock = clean(field(value,L"time"),5);
        if (date.empty()) date = today;
        bool daily = value.GetNamedBoolean(L"daily",false);
        if (field(task,L"date")!=date || field(task,L"time")!=clock || task.GetNamedBoolean(L"daily",false)!=daily) {
            task.SetNamedValue(L"snoozeUntil",nil());
            task.SetNamedValue(L"lastRemindedDate",nil());
        }
        task.SetNamedValue(L"id",str(id));
        task.SetNamedValue(L"title",str(clean(field(value,L"title"),120,true)));
        task.SetNamedValue(L"content",str(clean(field(value,L"content"),2048,true)));
        task.SetNamedValue(L"daily",flag(daily));
        task.SetNamedValue(L"date",str(date));
        task.SetNamedValue(L"time",str(clock));
        auto color = field(value,L"color",L"#F3D79B");
        for (auto& unit : color) unit = towupper(unit);
        task.SetNamedValue(L"color",str(color));
        validate(task);
        response.SetNamedValue(L"id",str(id));
    } else {
        require(index<next.Size(),L"待办不存在");
        auto task = next.GetObjectAt(index);
        if (command==L"todoDelete") next.RemoveAt(index);
        else if (command==L"todoComplete") {
            bool done = value.GetNamedBoolean(L"completed",true);
            task.SetNamedValue(L"completed",flag(done));
            task.SetNamedValue(L"completedDate",done ? str(today) : nil());
            task.SetNamedValue(L"snoozeUntil",nil());
        } else {
            auto delay = value.GetNamedNumber(L"minutes",0);
            require(command==L"todoSnooze" && (delay==10 || delay==60) && !completed(task,today),L"无法推迟提醒");
            auto date = field(task,L"date"), clock = field(task,L"time"), until = field(task,L"snoozeUntil");
            if (task.GetNamedBoolean(L"daily")) date = std::max(date,today);
            if (!until.empty()) { date=until.substr(0,10); clock=until.substr(11); }
            // 普通待办没有时刻，延后从当前时间起算。
            auto nextTime = std::max(parseDate(date,clock.empty() ? View(L"00:00") : View(clock)),parseDate(today,now))+minutes(static_cast<int>(delay));
            require(nextTime<sys_days(year(10000)/January/1),L"超出日期范围");
            task.SetNamedValue(L"snoozeUntil",str(std::format(L"{:%F %R}",nextTime)));
            task.SetNamedValue(L"lastRemindedDate",str(today));
        }
    }
    todos.commit(next);
    response.SetNamedValue(L"todos",list());
}

Text Tasks::poll() {
    for (unsigned index=0; index<todos.items.Size(); ++index) {
        auto task = todos.items.GetObjectAt(index);
        if (completed(task,today)) continue;
        auto date = field(task,L"date"), clock = field(task,L"time");
        auto until = field(task,L"snoozeUntil"), reminded = field(task,L"lastRemindedDate");
        if (until.empty() && clock.empty()) continue;
        bool daily = task.GetNamedBoolean(L"daily");
        if (!until.empty() ? until>today+L" "+now : date>today || (daily ? clock>now || reminded==today : !reminded.empty() || (date==today && clock>now))) continue;
        auto next = Array::Parse(todos.items.Stringify());
        auto due = next.GetObjectAt(index);
        due.SetNamedValue(L"snoozeUntil",nil());
        if (until.empty() || (daily && date<=today && clock<=now)) due.SetNamedValue(L"lastRemindedDate",str(today));
        todos.commit(next);
        return field(due,L"id");
    }
    return {};
}
}
