#include "store.h"
#include "i18n.h"

namespace island {
static unsigned normalizeStages(const Array& stages) {
    require(stages.Size() >= 2 && stages.Size() <= 12,
            i18n::trError("island.focus.err.stageCount", L"流程需要 2 到 12 个阶段"));
    unsigned total = 0;
    for (unsigned index = 0; index < stages.Size(); ++index) {
        auto stage = stages.GetObjectAt(index);
        auto name = clean(field(stage, L"name"), 40);
        stage.SetNamedValue(L"name", str(name.empty() ? i18n::trFormat("island.focus.defaultStageName", L"阶段 {index}",
                                                                       {{L"index", std::to_wstring(index + 1)}})
                                                      : name));
        auto seconds = integer(stage, L"seconds", 0, 60, 14400);
        total += seconds;
        require(seconds && total <= 86400,
                i18n::trError("island.focus.err.stageDuration", L"阶段时长无效或总时长超过 24 小时"));
    }
    return total;
}

static unsigned stageIndex(const Object& flow) {
    return integer(flow, L"stageIndex", 0, 0, flow.GetNamedArray(L"stages").Size() - 1);
}

static double limit(const Object& timer) {
    auto mode = field(timer, L"mode");
    if (mode == L"workflow") {
        auto flow = timer.GetNamedObject(L"workflow");
        return 1000 * flow.GetNamedArray(L"stages").GetObjectAt(stageIndex(flow)).GetNamedNumber(L"seconds");
    }
    return 1000 * timer.GetNamedNumber(mode == L"pomodoro" ? field(timer, L"phase") : L"duration");
}

double Focus::focused(double milliseconds) const {
    double total = 0;
    for (auto item : timers.items) {
        auto timer = item.GetObject();
        if (!timer.GetNamedBoolean(L"running") || timer.GetNamedBoolean(L"finished")) continue;
        auto mode = field(timer, L"mode");
        if (mode == L"workflow" || (mode == L"pomodoro" && field(timer, L"phase") == L"focus"))
            total += std::clamp(limit(timer) - timer.GetNamedNumber(L"elapsedMs"), 0., milliseconds);
    }
    return total;
}

static void revise(const Object& timer) {
    timer.SetNamedValue(L"revision", num(timer.GetNamedNumber(L"revision") + 1));
}

static void validateTimer(const Object& timer) {
    auto mode = field(timer, L"mode");
    require(mode == L"workflow" || mode == L"countdown" || mode == L"stopwatch" || mode == L"pomodoro",
            i18n::trError("island.focus.err.unknownMode", L"未知计时模式"));
    require(!clean(field(timer, L"name"), 60).empty(), i18n::trError("island.focus.err.invalidName", L"计时名称无效"));
    auto elapsed = timer.GetNamedNumber(L"elapsedMs");
    require(elapsed >= 0 && elapsed < 9e15 && std::floor(elapsed) == elapsed,
            i18n::trError("island.focus.err.invalidTime", L"时间无效"));
    if (mode == L"workflow") {
        auto flow = timer.GetNamedObject(L"workflow");
        normalizeStages(flow.GetNamedArray(L"stages"));
        stageIndex(flow);
    } else {
        auto phase = field(timer, L"phase");
        require((phase == L"focus" || phase == L"rest") && integer(timer, L"duration", 0, 1, 86400) &&
                    integer(timer, L"focus", 0, 1, 14400) && integer(timer, L"rest", 0, 1, 3600) &&
                    integer(timer, L"rounds", 0, 1, 16) && integer(timer, L"round", 0, 1, 16),
                i18n::trError("island.focus.err.invalidParams", L"计时参数无效"));
    }
    if (!timer.HasKey(L"laps")) timer.SetNamedValue(L"laps", Array{});
    auto laps = timer.GetNamedArray(L"laps");
    require(laps.Size() <= 200, i18n::trError("island.focus.err.invalidLap", L"无效计次"));
    double last = 0;
    for (auto lap : laps) {
        require(lap.GetNumber() > last && lap.GetNumber() <= elapsed,
                i18n::trError("island.focus.err.invalidLap", L"无效计次"));
        last = lap.GetNumber();
    }
    timer.SetNamedValue(L"revision", num(std::max(1., timer.GetNamedNumber(L"revision", 0))));
    if (timer.GetNamedBoolean(L"running")) {
        timer.SetNamedValue(L"running", flag(false));
        timer.SetNamedValue(L"pauseReason", str(L"manual"));
    }
    timer.GetNamedBoolean(L"finished");
}

void Focus::load(const Path& path) {
    timers.load(path.empty() ? path : path / L"timers.json", 8, validateTimer);
    templates.load(path.empty() ? path : path / L"workflows.json", 16, [](const Object& item) {
        require(!clean(field(item, L"name"), 60).empty(),
                i18n::trError("island.focus.err.invalidWorkflowName", L"流程名称无效"));
        normalizeStages(item.GetNamedArray(L"stages"));
    });
    invalidate();
}

void Focus::changeTemplate(View command, const Object& value, const Object& response) {
    auto next = Array::Parse(templates.items.Stringify());
    auto id = field(value, L"id");
    auto index = locate(next, id);
    if (!id.empty())
        require(index < next.Size(), i18n::trError("island.focus.err.templateNotFound", L"流程模板不存在"));
    if (command == L"workflowTemplateDelete") {
        require(index < next.Size(), i18n::trError("island.focus.err.templateNotFound", L"流程模板不存在"));
        next.RemoveAt(index);
    } else {
        auto stages = value.GetNamedArray(L"stages");
        normalizeStages(stages);
        auto name = clean(field(value, L"name"), 60);
        require(!name.empty(), i18n::trError("island.focus.err.workflowNameRequired", L"请填写流程名称"));
        if (id.empty()) {
            require(next.Size() < 16, i18n::trError("island.focus.err.maxTemplates", L"最多保存 16 个模板"));
            id = uniqueId(L"flow-");
            next.Append(Object{});
        }
        auto item = next.GetObjectAt(index);
        item.SetNamedValue(L"name", str(name));
        item.SetNamedValue(L"id", str(id));
        item.SetNamedValue(L"stages", stages);
        response.SetNamedValue(L"id", str(id));
    }
    templates.commit(next);
    response.SetNamedValue(L"templates", next);
}

static Object createTimer(const Object& value) {
    auto timer = Object::Parse(
        LR"({"phase":"focus","round":1,"elapsedMs":0,"revision":1,"finished":false,"laps":[],"pauseReason":null,"workflow":null,"todoId":null})");
    auto mode = field(value, L"mode", L"countdown");
    bool workflow = mode == L"workflow";
    require(workflow || mode == L"countdown" || mode == L"pomodoro" || mode == L"stopwatch",
            i18n::trError("island.focus.err.unknownMode", L"未知计时模式"));
    bool up = value.HasKey(L"countUp") && value.GetNamedBoolean(L"countUp");
    require(!up || workflow || mode == L"pomodoro",
            i18n::trError("island.focus.err.directionNotSupported", L"该模式无法切换方向"));
    auto name = clean(field(value, L"name"), 60);
    if (name.empty())
        name = workflow               ? i18n::tr("island.focus.defaultName.workflow", L"流程")
               : mode == L"pomodoro"  ? i18n::tr("island.focus.defaultName.pomodoro", L"番茄钟")
               : mode == L"stopwatch" ? i18n::tr("island.focus.defaultName.stopwatch", L"正向计时")
                                      : i18n::tr("island.focus.defaultName.countdown", L"计时器");
    timer.SetNamedValue(L"id", str(uniqueId(L"clock-")));
    timer.SetNamedValue(L"mode", str(mode));
    timer.SetNamedValue(L"name", str(name));
    timer.SetNamedValue(L"countUp", flag(up));
    timer.SetNamedValue(L"running", flag(!value.GetNamedBoolean(L"startPaused", false)));
    timer.SetNamedValue(L"duration", num(workflow ? 0 : integer(value, L"duration", 300, 1, 86400)));
    timer.SetNamedValue(L"focus", num(workflow ? 0 : integer(value, L"focus", 1500, 1, 14400)));
    timer.SetNamedValue(L"rest", num(workflow ? 0 : integer(value, L"rest", 300, 1, 3600)));
    timer.SetNamedValue(L"rounds", num(workflow ? 0 : integer(value, L"rounds", 4, 1, 16)));
    auto todo = field(value, L"todoId");
    require(validId(todo), i18n::trError("island.focus.err.invalidTodoId", L"关联待办标识无效"));
    if (!todo.empty()) timer.SetNamedValue(L"todoId", str(todo));
    if (workflow) {
        auto stages = value.GetNamedArray(L"stages");
        normalizeStages(stages);
        auto flow = Object::Parse(LR"({"stageIndex":0,"waiting":false,"templateId":null})");
        flow.SetNamedValue(L"stages", stages);
        auto id = field(value, L"templateId");
        if (!id.empty()) flow.SetNamedValue(L"templateId", str(id));
        timer.SetNamedValue(L"workflow", flow);
    }
    return timer;
}

static void changeTimer(const Object& timer, const Object& value, View action) {
    auto mode = field(timer, L"mode");
    auto flow = workflowOf(timer);
    auto waiting = flow && flow.GetNamedBoolean(L"waiting", false);
    bool finished = timer.GetNamedBoolean(L"finished"), running = timer.GetNamedBoolean(L"running");
    double elapsed = timer.GetNamedNumber(L"elapsedMs");
    if (action == L"direction") {
        require(mode == L"pomodoro" || flow,
                i18n::trError("island.focus.err.directionOnlyPomodoroWorkflow", L"仅番茄钟和流程可切换方向"));
        bool up = value.GetNamedBoolean(L"countUp");
        if (up == timer.GetNamedBoolean(L"countUp", false)) return;
        timer.SetNamedValue(L"countUp", flag(up));
    } else if (action == L"toggle" || action == L"pause" || action == L"resume") {
        require(!finished && !waiting, i18n::trError("island.focus.err.stageEnded", L"当前阶段已结束"));
        running = action == L"toggle" ? !running : action == L"resume";
        timer.SetNamedValue(L"running", flag(running));
        timer.SetNamedValue(L"pauseReason", running ? nil() : str(L"manual"));
    } else if (action == L"lap") {
        auto laps = timer.GetNamedArray(L"laps");
        require(mode == L"stopwatch" && running && !finished && laps.Size() < 200 && elapsed > 0 &&
                    (!laps.Size() || laps.GetNumberAt(laps.Size() - 1) < elapsed),
                i18n::trError("island.focus.err.cannotLap", L"无法计次"));
        laps.Append(num(elapsed));
    } else if (action == L"reset" || action == L"restart") {
        timer.SetNamedValue(L"running", flag(action == L"restart"));
        timer.SetNamedValue(L"finished", flag(false));
        timer.SetNamedValue(L"elapsedMs", num(0));
        timer.SetNamedValue(L"round", num(1));
        timer.SetNamedValue(L"phase", str(L"focus"));
        timer.SetNamedValue(L"laps", Array{});
        timer.SetNamedValue(L"pauseReason", nil());
        if (flow) {
            flow.SetNamedValue(L"stageIndex", num(0));
            flow.SetNamedValue(L"waiting", flag(false));
        }
    } else {
        require(flow != nullptr, i18n::trError("island.focus.err.actionNotApplicable", L"操作不适用"));
        auto index = stageIndex(flow);
        auto stages = flow.GetNamedArray(L"stages");
        if (action == L"edit") {
            auto next = value.GetNamedArray(L"stages");
            auto total = normalizeStages(next);
            if (!finished) {
                auto completed = index + unsigned(waiting);
                require(completed < next.Size(),
                        i18n::trError("island.focus.err.mustKeepCurrentStage", L"必须保留当前阶段"));
                for (unsigned stage = 0; stage < completed; ++stage) {
                    auto before = stages.GetObjectAt(stage), after = next.GetObjectAt(stage);
                    require(field(before, L"name") == field(after, L"name") &&
                                before.GetNamedNumber(L"seconds") == after.GetNamedNumber(L"seconds"),
                            i18n::trError("island.focus.err.mustKeepCompletedStage", L"必须保留已完成阶段"));
                }
                require(waiting || next.GetObjectAt(index).GetNamedNumber(L"seconds") * 1000 > elapsed,
                        i18n::trError("island.focus.err.stageDurationExceedsElapsed", L"阶段时长必须大于已用时间"));
            } else
                flow.SetNamedValue(L"stageIndex", num(next.Size() - 1));
            timer.SetNamedValue(L"duration", num(total));
            flow.SetNamedValue(L"stages", next);
        } else {
            require(!finished && (action == L"skip" || action == L"end" || action == L"extend5" ||
                                  (action == L"next" && waiting)),
                    i18n::trError("island.focus.err.workflowActionUnavailable", L"当前流程无法执行此操作"));
            bool end = action == L"end" || (action != L"extend5" && index + 1 == stages.Size());
            if (action == L"extend5") {
                auto stage = stages.GetObjectAt(index);
                double seconds = stage.GetNamedNumber(L"seconds");
                require(seconds < 14400, i18n::trError("island.focus.err.stageAtLimit", L"当前阶段已达上限"));
                stage.SetNamedValue(L"seconds", num(std::min(14400., seconds + 300)));
                normalizeStages(stages);
            } else if (end)
                timer.SetNamedValue(L"elapsedMs", num(limit(timer)));
            else {
                flow.SetNamedValue(L"stageIndex", num(index + 1));
                timer.SetNamedValue(L"elapsedMs", num(0));
            }
            timer.SetNamedValue(L"finished", flag(end));
            timer.SetNamedValue(L"running", flag(!end));
            timer.SetNamedValue(L"pauseReason", nil());
            flow.SetNamedValue(L"waiting", flag(false));
        }
    }
    revise(timer);
}

void Focus::operate(View command, const Object& value, const Object& response) {
    auto next = Array::Parse(timers.items.Stringify());
    if (command == L"timerCreate") {
        require(next.Size() < 8, i18n::trError("island.focus.err.maxTimers", L"最多保留 8 个计时器"));
        auto timer = createTimer(value);
        next.Append(timer);
        response.SetNamedValue(L"id", timer.Lookup(L"id"));
    } else {
        auto index = locate(next, field(value, L"id"));
        require(index < next.Size(), i18n::trError("island.focus.err.timerNotFound", L"计时器不存在"));
        auto timer = next.GetObjectAt(index);
        bool edit = command == L"timerWorkflowEdit";
        if (edit || value.HasKey(L"revision"))
            require(value.GetNamedNumber(L"revision", -1) == timer.GetNamedNumber(L"revision"),
                    i18n::trError("island.focus.err.staleRevision", L"计时状态已变化，请刷新"));
        auto action = field(value, L"action");
        require(action != L"edit", i18n::trError("island.focus.err.invalidAction", L"无效计时操作"));
        if (!edit && action == L"delete")
            next.RemoveAt(index);
        else
            changeTimer(timer, value, edit ? L"edit" : action);
    }
    timers.commit(next);
    invalidate();
    response.SetNamedValue(L"timers", list());
}

bool Focus::advance(double milliseconds, std::vector<Activity>* transitions) {
    bool changed = false;
    bool advanced = false;
    for (auto item : timers.items) {
        auto timer = item.GetObject();
        if (!timer.GetNamedBoolean(L"running") || timer.GetNamedBoolean(L"finished")) continue;
        auto mode = field(timer, L"mode");
        double elapsed = timer.GetNamedNumber(L"elapsedMs") + milliseconds;
        if (mode != L"stopwatch" && elapsed >= limit(timer)) {
            elapsed = limit(timer);
            bool rest = field(timer, L"phase") == L"rest";
            auto round = timer.GetNamedNumber(L"round", 1);
            if (mode == L"pomodoro" && (rest || round < timer.GetNamedNumber(L"rounds"))) {
                timer.SetNamedValue(L"phase", str(rest ? L"focus" : L"rest"));
                if (rest) timer.SetNamedValue(L"round", num(round + 1));
                elapsed = 0;
            } else {
                timer.SetNamedValue(L"running", flag(false));
                if (mode == L"workflow")
                    timer.GetNamedObject(L"workflow").SetNamedValue(L"waiting", flag(true));
                else
                    timer.SetNamedValue(L"finished", flag(true));
            }
            revise(timer);
            if (transitions) {
                timer.SetNamedValue(L"elapsedMs", num(elapsed));
                present(timer, transitions->emplace_back());
            }
            changed = true;
        }
        timer.SetNamedValue(L"elapsedMs", num(elapsed));
        if (milliseconds > 0 || changed) advanced = true;
    }
    if (advanced || changed) invalidate();
    return changed;
}

void Focus::present(const Object& timer, Activity& card) const {
    card.card = Card::timer;
    card.id = field(timer, L"id");
    card.title = field(timer, L"name");
    card.revision = timer.GetNamedNumber(L"revision");
    card.running = timer.GetNamedBoolean(L"running");
    auto mode = field(timer, L"mode");
    bool watch = mode == L"stopwatch", finished = timer.GetNamedBoolean(L"finished");
    card.timerIndefinite = watch;
    auto flow = workflowOf(timer);
    bool waiting = flow && flow.GetNamedBoolean(L"waiting", false);
    double elapsed = timer.GetNamedNumber(L"elapsedMs"), length = limit(timer);
    card.progress = static_cast<float>(watch ? std::fmod(elapsed, 60000.) / 60000 : std::min(1., elapsed / length));
    auto seconds = static_cast<uint64_t>(watch || timer.GetNamedBoolean(L"countUp", false)
                                             ? elapsed / 1000
                                             : std::ceil(std::max(0., length - elapsed) / 1000));
    card.value = std::format(L"{:02}:{:02}", seconds / 60 % 60, seconds % 60);
    if (seconds >= 3600) card.value = std::format(L"{:02}:", seconds / 3600) + card.value;
    card.primary = finished ? L"restart" : waiting ? L"next" : card.running ? L"pause" : L"resume";
    card.auxiliary = watch && card.running ? L"lap" : flow && !finished ? L"extend5" : L"reset";
    if (finished) {
        card.detail = i18n::tr("island.card.timer.done", L"已完成");
        return;
    }
    if (flow) {
        auto index = stageIndex(flow);
        auto stages = flow.GetNamedArray(L"stages");
        card.detail =
            i18n::trFormat("island.focus.subtitle.workflow", L"流程 · 第 {current} / {total} 阶段 · {stage}",
                           {{L"current", std::to_wstring(index + 1)},
                            {L"total", std::to_wstring(stages.Size())},
                            {L"stage", waiting ? i18n::tr("island.focus.subtitle.waitingNext", L"等待下一阶段")
                                               : field(stages.GetObjectAt(index), L"name")}});
    } else if (mode == L"pomodoro") {
        const auto roundNum = static_cast<unsigned>(std::max(1.0, timer.GetNamedNumber(L"round", 1.0)));
        const auto roundsNum = static_cast<unsigned>(std::max(1.0, timer.GetNamedNumber(L"rounds", 1.0)));
        card.detail =
            i18n::trFormat("island.focus.subtitle.pomodoro", L"{phase} · 第 {round} / {rounds} 轮",
                           {{L"phase", field(timer, L"phase") == L"focus" ? i18n::tr("island.workflow.focus", L"专注")
                                                                          : i18n::tr("island.workflow.rest", L"休息")},
                            {L"round", std::to_wstring(roundNum)},
                            {L"rounds", std::to_wstring(roundsNum)}});
    } else
        card.detail = watch ? i18n::tr("island.focus.subtitle.stopwatch", L"正向计时")
                            : i18n::tr("island.focus.subtitle.countdown", L"倒计时");
    if (!card.running && !waiting) card.detail += i18n::tr("island.focus.subtitle.pausedSuffix", L" · 已暂停");
}

Array Focus::list() const {
    const uint64_t localeGen = i18n::localeGeneration();
    if (cachedList_ && cachedRevision_ == revision_ && cachedLocaleGen_ == localeGen) return cachedList_;
    auto result = Array::Parse(timers.items.Stringify());
    for (auto item : result) {
        Activity card;
        auto timer = item.GetObject();
        present(timer, card);
        timer.SetNamedValue(L"clock", str(card.value));
        timer.SetNamedValue(L"subtitle", str(card.detail));
        timer.SetNamedValue(L"progress", num(card.progress));
    }
    cachedList_ = result;
    cachedRevision_ = revision_;
    cachedLocaleGen_ = localeGen;
    ++listRebuilds_;
    return cachedList_;
}
} // namespace island
