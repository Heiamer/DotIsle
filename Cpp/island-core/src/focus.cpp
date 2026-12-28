#include "store.h"
#include "focus_timer_core.h"

namespace island {
static int64_t currentEpochMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

static focus_timer::TimerMode parseTimerMode(View mode) noexcept {
    if (mode == L"pomodoro") return focus_timer::TimerMode::Pomodoro;
    if (mode == L"stopwatch") return focus_timer::TimerMode::Stopwatch;
    if (mode == L"workflow") return focus_timer::TimerMode::Workflow;
    return focus_timer::TimerMode::Countdown;
}

static double limit(const Object& timer);

static void stampTimerPersistence(const Object& timer, int64_t nowEpochMs) {
    const bool isRunning = timer.GetNamedBoolean(L"running", false);
    const bool isFinished = timer.GetNamedBoolean(L"finished", false);
    if (!isRunning || isFinished || nowEpochMs <= 0) {
        timer.SetNamedValue(L"deadlineEpochMs", nil());
        timer.SetNamedValue(L"lastSavedEpochMs", nil());
        return;
    }
    const auto mode = field(timer, L"mode");
    timer.SetNamedValue(L"lastSavedEpochMs", num(static_cast<double>(nowEpochMs)));
    if (mode == L"stopwatch") {
        timer.SetNamedValue(L"deadlineEpochMs", nil());
        return;
    }
    const double remainMs = std::max(0.0, limit(timer) - timer.GetNamedNumber(L"elapsedMs", 0.0));
    const int64_t deadline = nowEpochMs + static_cast<int64_t>(std::llround(remainMs));
    timer.SetNamedValue(L"deadlineEpochMs", num(static_cast<double>(deadline)));
}
static unsigned normalizeStages(const Array& stages) {
    require(stages.Size()>=2 && stages.Size()<=12,L"流程需要 2 到 12 个阶段");
    unsigned total = 0;
    for (unsigned index=0; index<stages.Size(); ++index) {
        auto stage = stages.GetObjectAt(index);
        auto name = clean(field(stage,L"name"),40);
        stage.SetNamedValue(L"name",str(name.empty() ? L"阶段 "+std::to_wstring(index+1) : name));
        auto seconds = integer(stage,L"seconds",0,60,14400);
        total += seconds;
        require(seconds && total<=86400,L"阶段时长无效或总时长超过 24 小时");
    }
    return total;
}

static unsigned stageIndex(const Object& flow) {
    return integer(flow,L"stageIndex",0,0,flow.GetNamedArray(L"stages").Size()-1);
}

static double limit(const Object& timer) {
    auto mode = field(timer,L"mode");
    if (mode==L"workflow") {
        auto flow = timer.GetNamedObject(L"workflow");
        return 1000*flow.GetNamedArray(L"stages").GetObjectAt(stageIndex(flow)).GetNamedNumber(L"seconds");
    }
    return 1000*timer.GetNamedNumber(mode==L"pomodoro" ? field(timer,L"phase") : L"duration");
}

double Focus::focused(double milliseconds) const {
    double total = 0;
    for (auto item : timers.items) {
        auto timer = item.GetObject();
        if (!timer.GetNamedBoolean(L"running") || timer.GetNamedBoolean(L"finished")) continue;
        auto mode = field(timer,L"mode");
        if (mode==L"workflow" || (mode==L"pomodoro" && field(timer,L"phase")==L"focus"))
            total += std::clamp(limit(timer)-timer.GetNamedNumber(L"elapsedMs"),0.,milliseconds);
    }
    return total;
}

static void revise(const Object& timer) {
    timer.SetNamedValue(L"revision",num(timer.GetNamedNumber(L"revision")+1));
}

static void validateTimer(const Object& timer) {
    auto mode = field(timer,L"mode");
    require(mode==L"workflow" || mode==L"countdown" || mode==L"stopwatch" || mode==L"pomodoro",L"未知计时模式");
    require(!clean(field(timer,L"name"),60).empty(),L"计时名称无效");
    auto elapsed = timer.GetNamedNumber(L"elapsedMs");
    require(elapsed>=0 && elapsed<9e15 && std::floor(elapsed)==elapsed,L"时间无效");
    if (mode==L"workflow") {
        auto flow = timer.GetNamedObject(L"workflow");
        normalizeStages(flow.GetNamedArray(L"stages"));
        stageIndex(flow);
    } else {
        auto phase = field(timer,L"phase");
        require((phase==L"focus" || phase==L"rest") && integer(timer,L"duration",0,1,86400) &&
            integer(timer,L"focus",0,1,14400) && integer(timer,L"rest",0,1,3600) &&
            integer(timer,L"rounds",0,1,16) && integer(timer,L"round",0,1,16),L"计时参数无效");
    }
    if (!timer.HasKey(L"laps")) timer.SetNamedValue(L"laps",Array{});
    auto laps = timer.GetNamedArray(L"laps");
    require(laps.Size()<=200,L"无效计次");
    double last = 0;
    for (auto lap : laps) {
        require(lap.GetNumber()>last && lap.GetNumber()<=elapsed,L"无效计次");
        last = lap.GetNumber();
    }
    timer.SetNamedValue(L"revision",num(std::max(1.,timer.GetNamedNumber(L"revision",0))));
    timer.GetNamedBoolean(L"running");
    timer.GetNamedBoolean(L"finished");
}

bool Focus::hasRunning() const {
    for (auto item : timers.items) {
        auto timer = item.GetObject();
        if (timer.GetNamedBoolean(L"running", false) && !timer.GetNamedBoolean(L"finished", false)) {
            return true;
        }
    }
    return false;
}

void Focus::load(const Path& path) {
    pendingRecoveryTransitions.clear();
    cachedList = nullptr;
    cachedDocRev = 0;
    ++runtimeRevision;
    timers.load(path.empty() ? path : path/L"timers.json",8,validateTimer);
    templates.load(path.empty() ? path : path/L"workflows.json",16,[](const Object& item) {
        require(!clean(field(item,L"name"),60).empty(),L"流程名称无效");
        normalizeStages(item.GetNamedArray(L"stages"));
    });
    if (!timers.error.empty()) return;
    const int64_t nowMs = currentEpochMs();
    bool anyRecovered = false;
    for (auto item : timers.items) {
        auto timer = item.GetObject();
        if (!timer.GetNamedBoolean(L"running", false) || timer.GetNamedBoolean(L"finished", false)) continue;
        focus_timer::TimerPersistedState st;
        auto modeStr = field(timer, L"mode");
        st.mode = parseTimerMode(modeStr);
        st.running = true;
        st.finished = false;
        st.elapsedMs = timer.GetNamedNumber(L"elapsedMs", 0.0);
        st.revision = timer.GetNamedNumber(L"revision", 1.0);
        if (st.mode == focus_timer::TimerMode::Workflow) {
            auto flow = workflowOf(timer);
            if (flow) {
                st.workflowWaiting = flow.GetNamedBoolean(L"waiting", false);
                st.workflowStageSec = flow.GetNamedArray(L"stages").GetObjectAt(stageIndex(flow)).GetNamedNumber(L"seconds", 60.0);
            }
        } else {
            st.durationSec = timer.GetNamedNumber(L"duration", 300.0);
            st.focusSec = timer.GetNamedNumber(L"focus", 1500.0);
            st.restSec = timer.GetNamedNumber(L"rest", 300.0);
            st.isRestPhase = field(timer, L"phase") == L"rest";
            st.round = static_cast<unsigned>(std::max(1.0, timer.GetNamedNumber(L"round", 1.0)));
            st.rounds = static_cast<unsigned>(std::max(1.0, timer.GetNamedNumber(L"rounds", 4.0)));
        }
        if (auto dv = timer.TryLookup(L"deadlineEpochMs"); dv && dv.ValueType() == JsonValueType::Number && std::isfinite(dv.GetNumber()) && dv.GetNumber() > 0.0) {
            st.hasDeadlineEpochMs = true;
            st.deadlineEpochMs = static_cast<int64_t>(std::llround(dv.GetNumber()));
        }
        if (auto sv = timer.TryLookup(L"lastSavedEpochMs"); sv && sv.ValueType() == JsonValueType::Number && std::isfinite(sv.GetNumber()) && sv.GetNumber() > 0.0) {
            st.hasLastSavedEpochMs = true;
            st.lastSavedEpochMs = static_cast<int64_t>(std::llround(sv.GetNumber()));
        }
        const auto outcome = focus_timer::recoverTimerOnLoad(st, nowMs);
        if (outcome.modified) {
            anyRecovered = true;
            timer.SetNamedValue(L"running", flag(st.running));
            timer.SetNamedValue(L"finished", flag(st.finished));
            timer.SetNamedValue(L"elapsedMs", num(st.elapsedMs));
            timer.SetNamedValue(L"revision", num(st.revision));
            timer.SetNamedValue(L"pauseReason", st.pauseReason.empty() ? nil() : str(st.pauseReason));
            if (st.mode == focus_timer::TimerMode::Pomodoro) {
                timer.SetNamedValue(L"phase", str(st.isRestPhase ? L"rest" : L"focus"));
                timer.SetNamedValue(L"round", num(static_cast<double>(st.round)));
            } else if (st.mode == focus_timer::TimerMode::Workflow) {
                if (auto flow = workflowOf(timer)) {
                    flow.SetNamedValue(L"waiting", flag(st.workflowWaiting));
                }
            }
            if (st.hasDeadlineEpochMs && st.deadlineEpochMs > 0) {
                timer.SetNamedValue(L"deadlineEpochMs", num(static_cast<double>(st.deadlineEpochMs)));
            } else {
                timer.SetNamedValue(L"deadlineEpochMs", nil());
            }
            if (st.hasLastSavedEpochMs && st.lastSavedEpochMs > 0) {
                timer.SetNamedValue(L"lastSavedEpochMs", num(static_cast<double>(st.lastSavedEpochMs)));
            } else {
                timer.SetNamedValue(L"lastSavedEpochMs", nil());
            }
            if (outcome.transitionOccurred) {
                Activity card;
                present(timer, card);
                pendingRecoveryTransitions.push_back(std::move(card));
            }
        }
    }
    if (anyRecovered) {
        ++runtimeRevision;
        if (!timers.path.empty()) {
            try { timers.commit(timers.items); } catch (...) {}
        }
    }
}

void Focus::changeTemplate(View command,const Object& value,const Object& response) {
    auto next = Array::Parse(templates.items.Stringify());
    auto id = field(value,L"id");
    auto index = locate(next,id);
    if (!id.empty()) require(index<next.Size(),L"流程模板不存在");
    if (command==L"workflowTemplateDelete") {
        require(index<next.Size(),L"流程模板不存在");
        next.RemoveAt(index);
    } else {
        auto stages = value.GetNamedArray(L"stages");
        normalizeStages(stages);
        auto name = clean(field(value,L"name"),60);
        require(!name.empty(),L"请填写流程名称");
        if (id.empty()) {
            require(next.Size()<16,L"最多保存 16 个模板");
            id = uniqueId(L"flow-");
            next.Append(Object{});
        }
        auto item = next.GetObjectAt(index);
        item.SetNamedValue(L"name",str(name));
        item.SetNamedValue(L"id",str(id));
        item.SetNamedValue(L"stages",stages);
        response.SetNamedValue(L"id",str(id));
    }
    templates.commit(next);
    response.SetNamedValue(L"templates",next);
}

static Object createTimer(const Object& value) {
    auto timer = Object::Parse(LR"({"phase":"focus","round":1,"elapsedMs":0,"revision":1,"finished":false,"laps":[],"pauseReason":null,"workflow":null,"todoId":null})");
    auto mode = field(value,L"mode",L"countdown");
    bool workflow = mode==L"workflow";
    require(workflow || mode==L"countdown" || mode==L"pomodoro" || mode==L"stopwatch",L"未知计时模式");
    bool up = value.HasKey(L"countUp") && value.GetNamedBoolean(L"countUp");
    require(!up || workflow || mode==L"pomodoro",L"该模式无法切换方向");
    auto name = clean(field(value,L"name"),60);
    if (name.empty()) name = workflow ? L"流程" : mode==L"pomodoro" ? L"番茄钟" : mode==L"stopwatch" ? L"正向计时" : L"计时器";
    timer.SetNamedValue(L"id",str(uniqueId(L"clock-")));
    timer.SetNamedValue(L"mode",str(mode));
    timer.SetNamedValue(L"name",str(name));
    timer.SetNamedValue(L"countUp",flag(up));
    timer.SetNamedValue(L"running",flag(!value.GetNamedBoolean(L"startPaused",false)));
    timer.SetNamedValue(L"duration",num(workflow ? 0 : integer(value,L"duration",300,1,86400)));
    timer.SetNamedValue(L"focus",num(workflow ? 0 : integer(value,L"focus",1500,1,14400)));
    timer.SetNamedValue(L"rest",num(workflow ? 0 : integer(value,L"rest",300,1,3600)));
    timer.SetNamedValue(L"rounds",num(workflow ? 0 : integer(value,L"rounds",4,1,16)));
    auto todo = field(value,L"todoId");
    require(validId(todo),L"关联待办标识无效");
    if (!todo.empty()) timer.SetNamedValue(L"todoId",str(todo));
    if (workflow) {
        auto stages = value.GetNamedArray(L"stages");
        normalizeStages(stages);
        auto flow = Object::Parse(LR"({"stageIndex":0,"waiting":false,"templateId":null})");
        flow.SetNamedValue(L"stages",stages);
        auto id = field(value,L"templateId");
        if (!id.empty()) flow.SetNamedValue(L"templateId",str(id));
        timer.SetNamedValue(L"workflow",flow);
    }
    stampTimerPersistence(timer, currentEpochMs());
    return timer;
}

static void changeTimer(const Object& timer,const Object& value,View action) {
    auto mode = field(timer,L"mode");
    auto flow = workflowOf(timer);
    auto waiting = flow && flow.GetNamedBoolean(L"waiting",false);
    bool finished = timer.GetNamedBoolean(L"finished"), running = timer.GetNamedBoolean(L"running");
    double elapsed = timer.GetNamedNumber(L"elapsedMs");
    if (action==L"direction") {
        require(mode==L"pomodoro" || flow,L"仅番茄钟和流程可切换方向");
        bool up = value.GetNamedBoolean(L"countUp");
        if (up==timer.GetNamedBoolean(L"countUp",false)) return;
        timer.SetNamedValue(L"countUp",flag(up));
    } else if (action==L"toggle" || action==L"pause" || action==L"resume") {
        require(!finished && !waiting,L"当前阶段已结束");
        running = action==L"toggle" ? !running : action==L"resume";
        timer.SetNamedValue(L"running",flag(running));
        timer.SetNamedValue(L"pauseReason",running ? nil() : str(L"manual"));
    } else if (action==L"lap") {
        auto laps = timer.GetNamedArray(L"laps");
        require(mode==L"stopwatch" && running && !finished && laps.Size()<200 && elapsed>0 &&
            (!laps.Size() || laps.GetNumberAt(laps.Size()-1)<elapsed),L"无法计次");
        laps.Append(num(elapsed));
    } else if (action==L"reset" || action==L"restart") {
        timer.SetNamedValue(L"running",flag(action==L"restart"));
        timer.SetNamedValue(L"finished",flag(false));
        timer.SetNamedValue(L"elapsedMs",num(0));
        timer.SetNamedValue(L"round",num(1));
        timer.SetNamedValue(L"phase",str(L"focus"));
        timer.SetNamedValue(L"laps",Array{});
        timer.SetNamedValue(L"pauseReason",nil());
        if (flow) {
            flow.SetNamedValue(L"stageIndex",num(0));
            flow.SetNamedValue(L"waiting",flag(false));
        }
    } else {
        require(flow!=nullptr,L"操作不适用");
        auto index = stageIndex(flow);
        auto stages = flow.GetNamedArray(L"stages");
        if (action==L"edit") {
            auto next = value.GetNamedArray(L"stages");
            auto total = normalizeStages(next);
            if (!finished) {
                auto completed = index+unsigned(waiting);
                require(completed<next.Size(),L"必须保留当前阶段");
                for (unsigned stage=0; stage<completed; ++stage) {
                    auto before = stages.GetObjectAt(stage), after = next.GetObjectAt(stage);
                    require(field(before,L"name")==field(after,L"name") && before.GetNamedNumber(L"seconds")==after.GetNamedNumber(L"seconds"),L"必须保留已完成阶段");
                }
                require(waiting || next.GetObjectAt(index).GetNamedNumber(L"seconds")*1000>elapsed,L"阶段时长必须大于已用时间");
            } else flow.SetNamedValue(L"stageIndex",num(next.Size()-1));
            timer.SetNamedValue(L"duration",num(total));
            flow.SetNamedValue(L"stages",next);
        } else {
            require(!finished && (action==L"skip" || action==L"end" || action==L"extend5" || (action==L"next" && waiting)),L"当前流程无法执行此操作");
            bool end = action==L"end" || (action!=L"extend5" && index+1==stages.Size());
            if (action==L"extend5") {
                auto stage = stages.GetObjectAt(index);
                double seconds = stage.GetNamedNumber(L"seconds");
                require(seconds<14400,L"当前阶段已达上限");
                stage.SetNamedValue(L"seconds",num(std::min(14400.,seconds+300)));
                normalizeStages(stages);
            } else if (end) timer.SetNamedValue(L"elapsedMs",num(limit(timer)));
            else {
                flow.SetNamedValue(L"stageIndex",num(index+1));
                timer.SetNamedValue(L"elapsedMs",num(0));
            }
            timer.SetNamedValue(L"finished",flag(end));
            timer.SetNamedValue(L"running",flag(!end));
            timer.SetNamedValue(L"pauseReason",nil());
            flow.SetNamedValue(L"waiting",flag(false));
        }
    }
    revise(timer);
    stampTimerPersistence(timer, currentEpochMs());
}

void Focus::operate(View command,const Object& value,const Object& response) {
    auto next = Array::Parse(timers.items.Stringify());
    if (command==L"timerCreate") {
        require(next.Size()<8,L"最多保留 8 个计时器");
        auto timer = createTimer(value);
        next.Append(timer);
        response.SetNamedValue(L"id",timer.Lookup(L"id"));
    } else {
        auto index = locate(next,field(value,L"id"));
        require(index<next.Size(),L"计时器不存在");
        auto timer = next.GetObjectAt(index);
        bool edit = command==L"timerWorkflowEdit";
        if (edit || value.HasKey(L"revision")) require(value.GetNamedNumber(L"revision",-1)==timer.GetNamedNumber(L"revision"),L"计时状态已变化，请刷新");
        auto action = field(value,L"action");
        require(action!=L"edit",L"无效计时操作");
        if (!edit && action==L"delete") next.RemoveAt(index);
        else changeTimer(timer,value,edit ? L"edit" : action);
    }
    timers.commit(next);
    response.SetNamedValue(L"timers",list());
}

bool Focus::advance(double milliseconds,std::vector<Activity>* transitions) {
    bool changed = false;
    bool tickedAny = false;
    for (auto item : timers.items) {
        auto timer = item.GetObject();
        if (!timer.GetNamedBoolean(L"running") || timer.GetNamedBoolean(L"finished")) continue;
        tickedAny = true;
        auto mode = field(timer,L"mode");
        double elapsed = timer.GetNamedNumber(L"elapsedMs")+milliseconds;
        if (mode!=L"stopwatch" && elapsed>=limit(timer)) {
            elapsed = limit(timer);
            bool rest = field(timer,L"phase")==L"rest";
            auto round = timer.GetNamedNumber(L"round",1);
            if (mode==L"pomodoro" && (rest || round<timer.GetNamedNumber(L"rounds"))) {
                timer.SetNamedValue(L"phase",str(rest ? L"focus" : L"rest"));
                if (rest) timer.SetNamedValue(L"round",num(round+1));
                elapsed = 0;
            } else {
                timer.SetNamedValue(L"running",flag(false));
                if (mode==L"workflow") timer.GetNamedObject(L"workflow").SetNamedValue(L"waiting",flag(true));
                else timer.SetNamedValue(L"finished",flag(true));
            }
            revise(timer);
            if (transitions) {
                timer.SetNamedValue(L"elapsedMs",num(elapsed));
                present(timer,transitions->emplace_back());
            }
            changed = true;
        }
        timer.SetNamedValue(L"elapsedMs",num(elapsed));
        stampTimerPersistence(timer, currentEpochMs());
    }
    if (tickedAny || changed) ++runtimeRevision;
    return changed;
}

void Focus::present(const Object& timer, Activity& card) const {
    card.card = Card::timer;
    card.id = field(timer,L"id");
    card.title = field(timer,L"name");
    card.revision = timer.GetNamedNumber(L"revision");
    card.running = timer.GetNamedBoolean(L"running");
    auto mode = field(timer,L"mode");
    bool watch = mode==L"stopwatch", finished = timer.GetNamedBoolean(L"finished");
    card.timerIndefinite = watch;
    auto flow = workflowOf(timer);
    bool waiting = flow && flow.GetNamedBoolean(L"waiting",false);
    double elapsed = timer.GetNamedNumber(L"elapsedMs"), length = limit(timer);
    card.progress = static_cast<float>(watch ? std::fmod(elapsed,60000.)/60000 : std::min(1.,elapsed/length));
    auto seconds = static_cast<uint64_t>(watch || timer.GetNamedBoolean(L"countUp",false) ? elapsed/1000 : std::ceil(std::max(0.,length-elapsed)/1000));
    card.value = std::format(L"{:02}:{:02}",seconds/60%60,seconds%60);
    if (seconds>=3600) card.value = std::format(L"{:02}:",seconds/3600)+card.value;
    card.primary = finished ? L"restart" : waiting ? L"next" : card.running ? L"pause" : L"resume";
    card.auxiliary = watch && card.running ? L"lap" : flow && !finished ? L"extend5" : L"reset";
    if (finished) { card.detail = L"已完成"; return; }
    if (flow) {
        auto index = stageIndex(flow);
        auto stages = flow.GetNamedArray(L"stages");
        card.detail = std::format(L"流程 · 第 {} / {} 阶段 · {}",index+1,stages.Size(),waiting ? L"等待下一阶段" : field(stages.GetObjectAt(index),L"name"));
    } else if (mode==L"pomodoro") {
        card.detail = std::format(L"{} · 第 {} / {} 轮",field(timer,L"phase")==L"focus" ? L"专注" : L"休息",timer.GetNamedNumber(L"round"),timer.GetNamedNumber(L"rounds"));
    } else card.detail = watch ? L"正向计时" : L"倒计时";
    if (!card.running && !waiting) card.detail += L" · 已暂停";
}

Array Focus::list() const {
    if (cachedList && cachedDocRev == timers.revision && cachedRuntimeRev == runtimeRevision) {
        return cachedList;
    }
    auto result = Array::Parse(timers.items.Stringify());
    for (auto item : result) {
        Activity card;
        auto timer = item.GetObject();
        present(timer,card);
        timer.SetNamedValue(L"clock",str(card.value));
        timer.SetNamedValue(L"subtitle",str(card.detail));
        timer.SetNamedValue(L"progress",num(card.progress));
    }
    cachedList = result;
    cachedDocRev = timers.revision;
    cachedRuntimeRev = runtimeRevision;
    ++listRebuildCount;
    return cachedList;
}
}
