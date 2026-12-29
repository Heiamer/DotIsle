// The focus page: timer_surface.rs render() (Original theme), the full-width
// workflow workspace from workflow.rs hero_full/editor_full/running_full, and the
// timer dialogs (TimerPreferences, WorkflowStage, WorkflowTemplate, WorkflowTemplates,
// WorkflowModules) from views.rs dialog / tool_preferences.rs. Timer math mirrors
// dotisle-focus engine.rs.
package ui

import (
	"dotisle/settings/i18n"
	"encoding/json"
	"fmt"
	"strings"
	"time"
	"unicode"

	"dotisle/settings/island"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// nanoStamp mirrors the Rust "flow-{nanos}"/"user-{nanos}" id scheme.
func nanoStamp() int64 { return time.Now().UnixNano() }

// ---- wire types (camelCase, dotisle-focus engine.rs) ----

type goStage struct {
	Name    string `json:"name"`
	Seconds int64  `json:"seconds"`
}

type goWorkflow struct {
	Stages     []goStage `json:"stages"`
	StageIndex int       `json:"stageIndex"`
	Waiting    bool      `json:"waiting"`
	TemplateID string    `json:"templateId"`
}

type goTimer struct {
	ID        string      `json:"id"`
	Name      string      `json:"name"`
	Mode      string      `json:"mode"`
	Duration  int64       `json:"duration"`
	Focus     int64       `json:"focus"`
	Rest      int64       `json:"rest"`
	Rounds    int64       `json:"rounds"`
	Round     int64       `json:"round"`
	Phase     string      `json:"phase"`
	ElapsedMs int64       `json:"elapsedMs"`
	Running   bool        `json:"running"`
	Finished  bool        `json:"finished"`
	Workflow  *goWorkflow `json:"workflow"`
	Revision  int64       `json:"revision"`
	Laps      []int64     `json:"laps"`
	CountUp   bool        `json:"countUp"`
	TodoID    string      `json:"todoId"`
}

func (a *App) timerItems() []goTimer {
	if a.State == nil {
		return nil
	}
	raw, ok := a.State["timers"].([]any)
	if !ok {
		return nil
	}
	items := make([]goTimer, 0, len(raw))
	for _, v := range raw {
		buf, err := json.Marshal(v)
		if err != nil {
			continue
		}
		var t goTimer
		if json.Unmarshal(buf, &t) == nil {
			items = append(items, t)
		}
	}
	return items
}

// formatTimerTime is dotisle-focus engine::format_time.
func formatTimerTime(s int64) string {
	if s >= 3600 {
		return fmt.Sprintf("%02d:%02d:%02d", s/3600, s/60%60, s%60)
	}
	return fmt.Sprintf("%02d:%02d", s/60, s%60)
}

func (t *goTimer) stage() *goStage {
	if t.Workflow == nil || t.Workflow.StageIndex < 0 || t.Workflow.StageIndex >= len(t.Workflow.Stages) {
		return nil
	}
	return &t.Workflow.Stages[t.Workflow.StageIndex]
}

// limitMs: workflow stage, pomodoro phase or plain duration, in ms.
func (t *goTimer) limitMs() int64 {
	if t.Mode == "workflow" {
		ms := int64(1000)
		if st := t.stage(); st != nil {
			if st.Seconds > 1 {
				ms = st.Seconds * 1000
			}
		}
		return ms
	}
	if t.Mode == "pomodoro" {
		if t.Phase == "rest" {
			return t.Rest * 1000
		}
		return t.Focus * 1000
	}
	return t.Duration * 1000
}

func (t *goTimer) remainingMs() int64 {
	limit := t.limitMs()
	if t.ElapsedMs >= limit {
		return 0
	}
	return limit - t.ElapsedMs
}

func (t *goTimer) clock() string {
	if t.Mode == "stopwatch" || t.CountUp {
		return formatTimerTime(t.ElapsedMs / 1000)
	}
	return formatTimerTime((t.remainingMs() + 999) / 1000)
}

func (t *goTimer) progress() float64 {
	if t.Mode == "stopwatch" {
		return float64(t.ElapsedMs%60000) / 60000
	}
	return clamp01(float64(t.ElapsedMs) / float64(max64(t.limitMs(), 1)))
}

func (t *goTimer) subtitle() string {
	if t.Finished {
		return tr(i18n.KeyCommonStatusCompleted)
	}
	if t.Mode == "workflow" {
		index, total, waiting := 0, 0, false
		stage := tr(i18n.KeyUiPagesFocus4ca39faa)
		if w := t.Workflow; w != nil {
			index, total, waiting = w.StageIndex, len(w.Stages), w.Waiting
			if st := t.stage(); st != nil {
				stage = st.Name
			}
		}
		state := ""
		switch {
		case waiting:
			state = tr(i18n.KeyUiPagesFocus8098533e)
		case t.Running:
			state = stage
		default:
			state = stage + tr(i18n.KeyUiPagesFocus00da6d16)
		}
		return fmt.Sprintf(tr(i18n.KeyUiPagesFocus1c85a71a), index+1, total, state)
	}
	var phase string
	switch {
	case t.Mode == "pomodoro":
		name := tr(i18n.KeyUiPagesFocusDa11d576)
		if t.Phase == "focus" {
			name = tr(i18n.KeyWidgetRingsFocus)
		}
		phase = fmt.Sprintf(tr(i18n.KeyUiPagesFocus512d7728), name, t.Round, t.Rounds)
	case t.Mode == "stopwatch":
		phase = tr(i18n.KeyUiPagesFocus56005b22)
	default:
		phase = tr(i18n.KeyWidgetCountdownTitle)
	}
	if t.Running {
		return phase
	}
	return phase + tr(i18n.KeyUiPagesFocus00da6d16)
}

func (t *goTimer) primaryAction() string {
	switch {
	case t.Finished:
		return "restart"
	case t.Mode == "workflow" && t.Workflow != nil && t.Workflow.Waiting:
		return "next"
	case t.Running:
		return "pause"
	}
	return "resume"
}

func max64(a, b int64) int64 {
	if a > b {
		return a
	}
	return b
}

// ---- page-local state (move into App centrally) ----

var focusUI struct {
	mode       int // 0 番茄钟 1 倒计时 2 秒表 3 流程 (Model::mode)
	minutes    int // Model::minutes, default 25
	seconds    int // Model::timer_seconds, 0 = None
	rest       int // Model::rest_seconds, default 300
	rounds     int // Model::timer_rounds, default 4
	selected   string
	modulePage int
}

type wfStageDraft struct {
	Name    string
	Minutes int
}

var workflowUI struct {
	stages       []wfStageDraft
	templateID   string
	templateName string
}

func defaultWorkflowStages() []wfStageDraft {
	return []wfStageDraft{{tr(i18n.KeyWidgetRingsFocus), 25}, {tr(i18n.KeyUiPagesFocusDa11d576), 5}, {tr(i18n.KeyUiPagesFocusD7b1f2cf), 10}}
}

func init() {
	focusUI.minutes, focusUI.rest, focusUI.rounds = 25, 300, 4
	workflowUI.stages = defaultWorkflowStages()
}

// focus dialog kinds (Model::dialog DialogKind).
const (
	fdNone = iota
	fdTimerPrefs
	fdStage
	fdTemplate
	fdTemplates
	fdModules
	fdModuleEdit
	fdWorkflow60
)

var focusDialog struct {
	kind           int
	workflowReturn int
	pLabel0        string
	pSecs          string
	pRest          string
	pRounds        string
	pUp            bool
	pErr           string
	sIndex         int // <0 appends a new stage
	sName          string
	sMins          string
	sErr           string
	tName          string
	tOverwrite     bool
	tErr           string
	mIndex         int // <0 creates a module
	mName          string
	mMins          string
	mErr           string
}

// fdClose closes whichever focus dialog is open (Action::CancelModal).
func fdClose() { focusDialog.kind = fdNone }

// ---- workflow draft ops (workflow.rs, exact messages) ----

const (
	wfStageMin    = 2
	wfStageMax    = 12
	wfStageMaxMin = 240
	wfStageStep   = 5
	wfTotalMaxMin = 24 * 60
)

func wfTotalMinutes(stages []wfStageDraft) int {
	total := 0
	for _, s := range stages {
		total += s.Minutes
	}
	return total
}

func wfSummary(stages []wfStageDraft) string {
	return fmt.Sprintf(tr(i18n.KeyUiPagesFocusFae9d8e2), wfTotalMinutes(stages), len(stages))
}

func wfAddStage(stage wfStageDraft) error {
	if len(workflowUI.stages) >= wfStageMax {
		return fmt.Errorf(tr(i18n.KeyUiPagesFocus4c683969), wfStageMax)
	}
	m := stage.Minutes
	if m < 1 {
		m = 1
	}
	if m > wfStageMaxMin {
		m = wfStageMaxMin
	}
	if wfTotalMinutes(workflowUI.stages)+m > wfTotalMaxMin {
		return fmt.Errorf("%s", tr(i18n.KeyUiPagesFocus113c1145))
	}
	workflowUI.stages = append(workflowUI.stages, wfStageDraft{stage.Name, m})
	return nil
}

func wfDeleteStage(index int) error {
	if index < 0 || index >= len(workflowUI.stages) {
		return fmt.Errorf("%s", tr(i18n.KeyUiPagesFocus2e053623))
	}
	if len(workflowUI.stages) <= wfStageMin {
		return fmt.Errorf(tr(i18n.KeyUiPagesFocus69114c42), wfStageMin)
	}
	workflowUI.stages = append(workflowUI.stages[:index], workflowUI.stages[index+1:]...)
	return nil
}

func wfMoveStage(index, delta int) error {
	if index < 0 || index >= len(workflowUI.stages) {
		return fmt.Errorf("%s", tr(i18n.KeyUiPagesFocus2e053623))
	}
	target := index + delta
	if target < 0 {
		return fmt.Errorf("%s", tr(i18n.KeyUiPagesFocusD92e5fd6))
	}
	if target >= len(workflowUI.stages) {
		return fmt.Errorf("%s", tr(i18n.KeyUiPagesFocusE2e50393))
	}
	stages := workflowUI.stages
	stages[index], stages[target] = stages[target], stages[index]
	return nil
}

func wfNudgeStage(index, delta int) error {
	if index < 0 || index >= len(workflowUI.stages) {
		return fmt.Errorf("%s", tr(i18n.KeyUiPagesFocus2e053623))
	}
	next := workflowUI.stages[index].Minutes + delta
	if next < 1 {
		next = 1
	}
	if next > wfStageMaxMin {
		next = wfStageMaxMin
	}
	if next == workflowUI.stages[index].Minutes {
		return nil
	}
	others := 0
	for i, s := range workflowUI.stages {
		if i != index {
			others += s.Minutes
		}
	}
	if others+next > wfTotalMaxMin {
		return fmt.Errorf("%s", tr(i18n.KeyUiPagesFocus113c1145))
	}
	workflowUI.stages[index].Minutes = next
	return nil
}

// wfApplyStage is workflow.rs apply_stage; index < 0 appends.
func wfApplyStage(index int, name, minutes string) error {
	var mins int
	if _, err := fmt.Sscanf(strings.TrimSpace(minutes), "%d", &mins); err != nil {
		return fmt.Errorf("%s", tr(i18n.KeyUiPagesFocus8661a746))
	}
	if mins < 1 || mins > wfStageMaxMin {
		return fmt.Errorf("%s", tr(i18n.KeyUiPagesFocusB3bb644a))
	}
	name = strings.TrimSpace(name)
	if len([]rune(name)) > 40 {
		return fmt.Errorf("%s", tr(i18n.KeyUiPagesFocusBfff08f8))
	}
	for _, r := range name {
		if unicode.IsControl(r) {
			return fmt.Errorf("%s", tr(i18n.KeyUiPagesFocusBfff08f8))
		}
	}
	others := 0
	for i, s := range workflowUI.stages {
		if i != index {
			others += s.Minutes
		}
	}
	if others+mins > wfTotalMaxMin {
		return fmt.Errorf("%s", tr(i18n.KeyUiPagesFocus113c1145))
	}
	if index >= 0 && index < len(workflowUI.stages) {
		if name == "" {
			name = fmt.Sprintf(tr(i18n.KeyUiPagesFocus5ba97cfb), index+1)
		}
		workflowUI.stages[index] = wfStageDraft{name, mins}
		return nil
	}
	if len(workflowUI.stages) >= wfStageMax {
		return fmt.Errorf(tr(i18n.KeyUiPagesFocus4c683969), wfStageMax)
	}
	if name == "" {
		name = fmt.Sprintf(tr(i18n.KeyUiPagesFocus5ba97cfb), len(workflowUI.stages)+1)
	}
	workflowUI.stages = append(workflowUI.stages, wfStageDraft{name, mins})
	return nil
}

// wfStagePayload is workflow.rs stage_payload, the timerCreate/template stages array.
func wfStagePayload(stages []wfStageDraft) ([]map[string]any, error) {
	if len(stages) < wfStageMin || len(stages) > wfStageMax {
		return nil, fmt.Errorf(tr(i18n.KeyUiPagesFocus45716399), wfStageMin, wfStageMax)
	}
	out := make([]map[string]any, 0, len(stages))
	total := 0
	for i, s := range stages {
		if s.Minutes < 1 || s.Minutes > wfStageMaxMin {
			return nil, fmt.Errorf(tr(i18n.KeyUiPagesFocus14b35cad), i+1)
		}
		total += s.Minutes
		name := strings.TrimSpace(s.Name)
		if len([]rune(name)) > 40 {
			return nil, fmt.Errorf("%s", tr(i18n.KeyUiPagesFocusBfff08f8))
		}
		for _, r := range name {
			if unicode.IsControl(r) {
				return nil, fmt.Errorf("%s", tr(i18n.KeyUiPagesFocusBfff08f8))
			}
		}
		if name == "" {
			name = fmt.Sprintf(tr(i18n.KeyUiPagesFocus5ba97cfb), i+1)
		}
		out = append(out, map[string]any{"name": name, "seconds": int64(s.Minutes) * 60})
	}
	if total > wfTotalMaxMin {
		return nil, fmt.Errorf("%s", tr(i18n.KeyUiPagesFocus113c1145))
	}
	return out, nil
}

// goTemplate mirrors dotisle-focus Template.
type goTemplate struct {
	ID     string    `json:"id"`
	Name   string    `json:"name"`
	Stages []goStage `json:"stages"`
}

func (a *App) templates() []goTemplate {
	if a.State == nil {
		return nil
	}
	raw, ok := a.State["templates"].([]any)
	if !ok {
		return nil
	}
	out := make([]goTemplate, 0, len(raw))
	for _, v := range raw {
		buf, err := json.Marshal(v)
		if err != nil {
			continue
		}
		var t goTemplate
		if json.Unmarshal(buf, &t) == nil {
			out = append(out, t)
		}
	}
	return out
}

// goModule mirrors workflow.rs WorkflowModule.
type goModule struct {
	ID      string
	Name    string
	Minutes int
	Kind    uint8
}

// modules is workflow.rs modules(): native-user data, else the six built-ins.
func (a *App) modules() []goModule {
	raw, ok := a.pref("WorkflowModules").([]any)
	if !ok {
		return []goModule{
			{"builtin-thinking", tr(i18n.KeyUiPagesFocus692b2e74), 5, 0},
			{"builtin-focus", tr(i18n.KeyWidgetRingsFocus), 25, 1},
			{"builtin-rest", tr(i18n.KeyUiPagesFocusDa11d576), 5, 2},
			{"builtin-review", tr(i18n.KeyUiPagesFocusD7b1f2cf), 10, 3},
			{"builtin-move", tr(i18n.KeyUiPagesFocusE3ee23a5), 3, 4},
			{"builtin-custom", tr(i18n.KeyUiFocusSession60C493338e), 10, 5},
		}
	}
	out := make([]goModule, 0, len(raw))
	for _, v := range raw {
		item, ok := v.(map[string]any)
		if !ok {
			continue
		}
		id, _ := item["id"].(string)
		name, _ := item["name"].(string)
		minutes, _ := item["minutes"].(float64)
		kind, _ := item["kind"].(float64)
		if id == "" || name == "" {
			continue
		}
		m := int(minutes)
		if m < 1 {
			m = 1
		}
		if m > wfStageMaxMin {
			m = wfStageMaxMin
		}
		k := uint8(kind)
		if k > 5 {
			k = 5
		}
		out = append(out, goModule{id, name, m, k})
	}
	return out
}

// ---- commands ----

// timerAction sends timerAction {id, action, revision} (model.rs timer_action_value).
func (a *App) timerAction(id, action string) {
	for _, t := range a.timerItems() {
		if t.ID == id {
			a.command("timerAction", map[string]any{"id": id, "action": action, "revision": t.Revision})
			return
		}
	}
}

// sendTimerCreate sends timerCreate and selects the created timer from the reply
// (apply_native_reply: self.selected = reply["id"]).
func (a *App) sendTimerCreate(payload map[string]any) {
	a.startAsync(func() {
		reply, err := island.Request("timerCreate", payload)
		a.applyAsync(func() {
			if a.applyCommandReply("timerCreate", reply, err) {
				return
			}
			if err == nil && reply["success"] == true {
				if id, _ := reply["id"].(string); id != "" {
					focusUI.selected = id
				}
			}
			a.Refresh()
		})
	})
}

// ---- the page ----

// focusPage mirrors timer_surface.rs render() + workflow.rs hero_full.
func (a *App) focusPage(x, y, w float32) float32 {
	focusUI.mode = max(0, min(3, focusUI.mode))
	p := &a.Palette
	s := &p.Scheme
	timers := a.timerItems()
	var selected *goTimer
	if focusUI.selected != "" {
		for i := range timers {
			if timers[i].ID == focusUI.selected {
				selected = &timers[i]
			}
		}
	}

	// Local height pass, mirroring the Rust cy flow.
	runningWorkflow := focusUI.mode == 3 && selected != nil && selected.Mode == "workflow"
	bottom := float32(0)
	{
		by := float32(64)
		if focusUI.mode == 3 {
			by = a.workflowHeight(w, runningWorkflow)
		} else {
			by += timerStudioHeight
			if focusUI.mode == 2 && selected != nil && len(selected.Laps) > 0 {
				by += 40 + float32(min(len(selected.Laps), 10))*56 + 12
			}
			by += 24
		}
		if !runningWorkflow {
			bottom = by + 60 + float32(len(timers))*100
			if len(timers) == 0 {
				bottom += 44
			}
		} else {
			bottom = by
		}
	}

	page := ui.Box().Style(style.Margin(y, 0, 0, x), style.Width(w), style.Height(bottom))
	page.Children(func() {
		Segmented(p, 0, 0, w, []string{tr(i18n.KeyWidgetFocusPomodoro), tr(i18n.KeyWidgetCountdownTitle), tr(i18n.KeyIslandTimerStopwatch), tr(i18n.KeyUiFocusSession6009d316b9)}, focusUI.mode, func(index int) {
			focusUI.mode, focusUI.selected = index, ""
		})

		if focusUI.mode == 3 {
			a.workflowHeroFull(p, selected, 0, 64, w)
		} else {
			a.timerCards(p, selected, 0, 64, w)
			ly := float32(64 + timerStudioHeight + 24)
			if focusUI.mode == 2 && selected != nil && len(selected.Laps) > 0 {
				Label(tr(i18n.KeyUiPagesFocus83b85bc5), 0, ly, 16, s.OnSurface, true, w-8)
				ly += 40
				laps := selected.Laps
				start := len(laps) - 10
				if start < 0 {
					start = 0
				}
				for index := len(laps) - 1; index >= start; index-- {
					previous := int64(0)
					if index > 0 {
						previous = laps[index-1]
					}
					Panel(p, 0, ly, w, 48, s.Container)
					Label(fmt.Sprintf(tr(i18n.KeyUiPagesFocus9920c1c6), index+1), 20, ly+13, 14, s.OnSurface, false, 120)
					Label(fmt.Sprintf(tr(i18n.KeyUiPagesFocus1164a4be),
						formatTimerTime((laps[index]-previous)/1000),
						formatTimerTime(laps[index]/1000)), 160, ly+13, 14, s.OnSurfaceVariant, false, w-180)
					ly += 56
				}
				ly += 12
			}
			a.timerList(p, timers, ly, w)
		}
	})
	a.focusDialogs()
	return y + bottom
}

// startTimer is Action::StartTimer for modes 0..2 (model.rs remote_action).
func (a *App) startTimer(_ string) {
	mode := [3]string{"pomodoro", "countdown", "stopwatch"}[max(0, min(focusUI.mode, 2))]
	dur := int64(focusUI.minutes * 60)
	if focusUI.seconds > 0 {
		dur = int64(focusUI.seconds)
	}
	a.sendTimerCreate(map[string]any{
		"mode":     mode,
		"duration": dur,
		"focus":    dur,
		"rest":     int64(focusUI.rest),
		"rounds":   int64(focusUI.rounds),
	})
}

// timerList is the 计时列表 block of timer_surface.rs.
func (a *App) timerList(p *Palette, timers []goTimer, ly, w float32) {
	s := &p.Scheme
	Label(tr(i18n.KeyUiPagesFocusD7e9e922), 0, ly+8, 20, s.OnSurface, true, w-176)
	Button(p, tr(i18n.KeyUiPagesFocus4eac505a), w-148, ly, 148, 44, tr(i18n.KeyUiPagesFocus4eac505a), "add", true, len(timers) < 8, func() {
		a.startTimer("")
	})
	ly += 60
	for i := range timers {
		t := &timers[i]
		appleWidgetSurface(p, overviewRect{"", 0, ly, w, 86})
		sel := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(0), style.Top(ly), style.Width(w-132), style.Height(86), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiOverviewEditor70b20820) + t.Name)
		hoverLayer(&sel, style.Transparent, s.OnSurface, true)
		// TODO(mygo 1.0): this handler changes focusUI.selected, focusUI.mode, which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
		sel.OnClick(func() {
			// Action::SelectTimer re-maps the mode from the timer.
			focusUI.selected = t.ID
			switch t.Mode {
			case "countdown":
				focusUI.mode = 1
			case "stopwatch":
				focusUI.mode = 2
			case "workflow":
				focusUI.mode = 3
			default:
				focusUI.mode = 0
			}
		})
		running := uint32(s.Outline)
		if t.Running {
			running = s.Primary
		}
		// TODO(mygo 1.0): .Background(Col(running)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(18), style.Top(ly+21), style.Width(4), style.Height(44), style.Radius(2), style.Background(Col(running))).IgnoreInput(true)
		Label(t.Name, 36, ly+16, 15.5, s.OnSurface, true, w-340)
		Label(t.subtitle(), 36, ly+48, 12, s.OnSurfaceVariant, false, w-340)
		Label(t.clock(), w-300, ly+25, 25, s.Primary, true, 160)
		playIcon := "play_arrow"
		if t.Running {
			playIcon = "pause"
		}
		IconButton(p, tr(i18n.KeyUiPagesFocus2c0e6658), w-120, ly+21, 44, 44, playIcon, false, true, func() {
			a.timerAction(t.ID, t.primaryAction())
		})
		IconButton(p, tr(i18n.KeyUiPagesFocus3b0ec029), w-64, ly+21, 44, 44, "delete", false, true, func() {
			a.timerAction(t.ID, "delete")
		})
		ly += 100
	}
	if len(timers) == 0 {
		Label(tr(i18n.KeyUiPagesFocusB708d604), 0, ly+8, 13, s.OnSurfaceVariant, false, w)
	}
}

// openTimerPrefs is tool_preferences.rs edit_timer_preferences.
func (a *App) openTimerPrefs() {
	focusDialog.kind = fdTimerPrefs
	focusDialog.pErr = ""
	focusDialog.pUp = a.pref("FocusCountUp") == true
	if focusUI.mode == 0 {
		focusDialog.pLabel0 = tr(i18n.KeyUiPagesFocus95ea6106)
	} else {
		focusDialog.pLabel0 = tr(i18n.KeyUiPagesFocus3f4fec8c)
	}
	secs := focusUI.seconds
	if secs == 0 {
		secs = focusUI.minutes * 60
	}
	focusDialog.pSecs = fmt.Sprintf("%d", secs)
	focusDialog.pRest = fmt.Sprintf("%d", focusUI.rest)
	focusDialog.pRounds = fmt.Sprintf("%d", focusUI.rounds)
}

// saveTimerPrefs is tool_preferences.rs save_timer_preferences.
func (a *App) saveTimerPrefs() {
	parse := func(s string) (int, bool) {
		var v int
		if _, err := fmt.Sscanf(strings.TrimSpace(s), "%d", &v); err != nil {
			return 0, false
		}
		return v, true
	}
	secs, ok1 := parse(focusDialog.pSecs)
	rest, ok2 := parse(focusDialog.pRest)
	rounds, ok3 := parse(focusDialog.pRounds)
	if !ok1 || !ok2 || !ok3 {
		focusDialog.pErr = tr(i18n.KeyUiPagesFocus71353d08)
		return
	}
	limit := 86400
	if focusUI.mode == 0 {
		limit = 14400
	}
	if secs == 0 || secs > limit {
		focusDialog.pErr = tr(i18n.KeyUiPagesFocus25689745)
		return
	}
	if rest < 1 || rest > 3600 || rounds < 1 || rounds > 16 {
		focusDialog.pErr = tr(i18n.KeyUiPagesFocusD7b2dbe8)
		return
	}
	focusUI.seconds = secs
	focusUI.minutes = (secs + 59) / 60
	focusUI.rest = rest
	focusUI.rounds = rounds
	focusUI.selected = ""
	a.pushNative("FocusCountUp", focusDialog.pUp)
	fdClose()
}

// ---- workflow workspace (workflow.rs hero_full) ----

// focusMsg holds the last toast message; the toast strip itself is rendered by
// views.rs render() in the Rust app and needs central wiring in the Go shell.
var focusMsg string

// workflowHeight computes the absolute content bottom of the mode-3 branch.
func (a *App) workflowHeight(w float32, running bool) float32 {
	c := ui.Current()
	_ = c
	if running {
		return 64 + 392
	}
	heroH := float32(196)
	if w >= 860 {
		heroH = 132
	}
	cy := 64 + heroH + 18 + 30 + float32(len(workflowUI.stages))*72 + 6 + 26
	mods := len(a.modules()) + 1 // plus the 自定义阶段 chip
	cols := 3
	if w >= 880 {
		cols = 4
	}
	rows := (mods + cols - 1) / cols
	return cy + float32(rows)*44 + 6
}

// workflowHeroFull is workflow.rs hero_full.
func (a *App) workflowHeroFull(p *Palette, t *goTimer, lx, ly, w float32) {
	if t != nil && t.Mode == "workflow" {
		a.runningFull(p, t, lx, ly, w)
		return
	}
	a.editorFull(p, lx, ly, w)
}

// heroButton is workflow.rs hero_button: pill with radius h/2-8, 13.5px bold label.
func heroButton(p *Palette, label string, x, y, w, h float32, icon string, primary, enabled bool, onClick func()) {
	s := &p.Scheme
	bg, fg := uint32(s.High), uint32(s.OnSurfaceVariant)
	if enabled {
		if primary {
			bg, fg = s.Primary, s.OnPrimary
		} else {
			bg, fg = s.Surface, s.OnSurface
		}
	}
	// TODO(mygo 1.0): .Background(Col(bg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	e := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Justify(style.Center), style.Align(style.Center), style.Radius(ButtonRadius), style.Background(Col(bg)), style.Cursor(style.CursorPointer)).Label(label)
	if !enabled {
		e.Disabled(true)
	}
	hoverLayer(&e, Col(bg), fg, enabled)
	if enabled && onClick != nil {
		e.OnClick(onClick)
	}
	e.Children(func() {
		if icon != "" {
			// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			if svg := Symbol(icon); svg != nil {
				// TODO(mygo 1.0): .TextColor(Col(fg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Icon(svg).Style(style.FontSize(18), style.TextColor(Col(fg)), style.Position(style.Absolute), style.Left(16), style.Top((h-18)/2))
			}
			ui.Box().Style(style.Position(style.Absolute), style.Left(32), style.Top(0), style.Width(w-40), style.Height(h), style.Justify(style.Center), style.Align(style.Center)).Children(func() {
				// TODO(mygo 1.0): .TextColor(Col(fg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Text(label).Style(style.Font(textFamily(label)), style.FontSize(13.5), style.FixedLineHeight(LineHeight(13.5)), style.TextColor(Col(fg)), style.FontWeight(500), style.SingleLine(true))
			})
			return
		}
		// TODO(mygo 1.0): .TextColor(Col(fg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Text(label).Style(style.Font(textFamily(label)), style.FontSize(13.5), style.FixedLineHeight(LineHeight(13.5)), style.TextColor(Col(fg)), style.FontWeight(500), style.SingleLine(true))
	})
}

// quickChip is workflow.rs quick_chip: 18px-radius add chip with a leading plus.
func quickChip(p *Palette, label string, x, y, w float32, enabled bool, onClick func()) {
	s := &p.Scheme
	bg := uint32(s.Container)
	fg := uint32(s.OnSurface)
	plus := uint32(s.Primary)
	if !enabled {
		bg, fg, plus = s.High, s.OnSurfaceVariant, s.Outline
	}
	// TODO(mygo 1.0): .Background(Col(bg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	e := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(36), style.Cursor(style.CursorPointer), style.Radius(18), style.Background(Col(bg))).Label(label)
	if !enabled {
		e.Disabled(true)
	}
	hoverLayer(&e, Col(bg), s.OnSurface, enabled)
	if enabled && onClick != nil {
		e.OnClick(onClick)
	}
	e.Children(func() {
		// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		if svg := Symbol("add"); svg != nil {
			// TODO(mygo 1.0): .TextColor(Col(plus)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Icon(svg).Style(style.FontSize(16), style.TextColor(Col(plus)), style.Position(style.Absolute), style.Left(13), style.Top(10))
		}
		ui.Box().Style(style.Position(style.Absolute), style.Left(34), style.Top(0), style.Width(w-42), style.Height(36), style.Justify(style.Center), style.Align(style.Center)).Children(func() {
			// TODO(mygo 1.0): .TextColor(Col(fg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Text(label).Style(style.Font(textFamily(label)), style.FontSize(12.5), style.FixedLineHeight(LineHeight(12.5)), style.TextColor(Col(fg)), style.SingleLine(true))
		})
	})
}

// rowStep is workflow.rs row_step: a 2px minus line or a 16px plus icon.
func rowStep(p *Palette, x, y, w, h float32, plus bool, label string, enabled bool, onClick func()) {
	s := &p.Scheme
	fg := uint32(s.OnSurface)
	if !enabled {
		fg = s.Outline
	}
	e := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Justify(style.Center), style.Align(style.Center), style.Radius(10), style.Cursor(style.CursorPointer)).Label(label)
	if !enabled {
		e.Disabled(true)
	}
	hoverLayer(&e, style.Transparent, s.OnSurface, enabled)
	if enabled && onClick != nil {
		e.OnClick(onClick)
	}
	e.Children(func() {
		if plus {
			// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			if svg := Symbol("add"); svg != nil {
				// TODO(mygo 1.0): .TextColor(Col(fg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Icon(svg).Style(style.FontSize(16), style.TextColor(Col(fg)))
			}
			return
		}
		ui.Box().Style(style.Width(w), style.Height(h)).Draw(func(pc *ui.Painter, r ui.Rect) {
			var path ui.Path
			path.MoveTo(r.X+r.W/2-6, r.Y+r.H/2)
			path.LineTo(r.X+r.W/2+6, r.Y+r.H/2)
			pc.StrokePath(&path, 2, Col(fg))
		})
	})
}

// rowIcon is workflow.rs row_icon: an 18px glyph on a 10px-radius hit box.
func rowIcon(p *Palette, x, y, w, h float32, icon, label string, enabled bool, onClick func()) {
	s := &p.Scheme
	fg := uint32(s.OnSurfaceVariant)
	if !enabled {
		fg = s.Outline
	}
	e := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Justify(style.Center), style.Align(style.Center), style.Radius(10), style.Cursor(style.CursorPointer)).Label(label)
	if !enabled {
		e.Disabled(true)
	}
	hoverLayer(&e, style.Transparent, s.OnSurfaceVariant, enabled)
	if enabled && onClick != nil {
		e.OnClick(onClick)
	}
	e.Children(func() {
		// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		if svg := Symbol(icon); svg != nil {
			// TODO(mygo 1.0): .TextColor(Col(fg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Icon(svg).Style(style.FontSize(18), style.TextColor(Col(fg)))
		}
	})
}

// rowChevron is workflow.rs row_chevron: a stroked 2px round-cap chevron.
func rowChevron(p *Palette, x, y, w, h float32, up bool, label string, enabled bool, onClick func()) {
	s := &p.Scheme
	fg := uint32(s.OnSurfaceVariant)
	if !enabled {
		fg = s.Outline
	}
	e := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(8), style.Cursor(style.CursorPointer)).Label(label)
	if !enabled {
		e.Disabled(true)
	}
	hoverLayer(&e, style.Transparent, s.OnSurfaceVariant, enabled)
	if enabled && onClick != nil {
		e.OnClick(onClick)
	}
	e.Children(func() {
		ui.Box().Style(style.Width(w), style.Height(h)).Draw(func(pc *ui.Painter, r ui.Rect) {
			cx, cy := r.X+r.W/2, r.Y+r.H/2
			var path ui.Path
			if up {
				path.MoveTo(cx-4.5, cy+3)
				path.LineTo(cx, cy-3)
				path.LineTo(cx+4.5, cy+3)
			} else {
				path.MoveTo(cx-4.5, cy-3)
				path.LineTo(cx, cy+3)
				path.LineTo(cx+4.5, cy-3)
			}
			pc.StrokePath(&path, 2, Col(fg))
		})
	})
}

// startWorkflow is Model::start_workflow (workflow.rs start_payload).
func (a *App) startWorkflow() {
	stages, err := wfStagePayload(workflowUI.stages)
	if err != nil {
		focusMsg = err.Error()
		return
	}
	name := strings.TrimSpace(workflowUI.templateName)
	if name == "" {
		name = tr(i18n.KeyUiPagesFocusE0f62651)
	} else if r := []rune(name); len(r) > 60 {
		name = string(r[:60])
	}
	payload := map[string]any{"mode": "workflow", "name": name, "stages": stages}
	if workflowUI.templateID != "" {
		payload["templateId"] = workflowUI.templateID
	}
	a.sendTimerCreate(payload)
}

// wfEditCopy is workflow.rs copy_stages_from_timer + Model::workflow_edit_copy.
func (a *App) wfEditCopy(id string) {
	var t *goTimer
	for i := range a.timerItems() {
		if a.timerItems()[i].ID == id {
			t = &a.timerItems()[i]
		}
	}
	if t == nil || t.stage() == nil {
		focusMsg = tr(i18n.KeyUiPagesFocus257ca83e)
		return
	}
	stages := make([]wfStageDraft, 0, len(t.Workflow.Stages))
	for index := t.Workflow.StageIndex; index < len(t.Workflow.Stages); index++ {
		st := t.Workflow.Stages[index]
		minutes := (st.Seconds + 59) / 60
		if index == t.Workflow.StageIndex {
			minutes = (t.remainingMs() + 59999) / 60000
		}
		if minutes < 1 {
			minutes = 1
		}
		if minutes > wfStageMaxMin {
			minutes = wfStageMaxMin
		}
		stages = append(stages, wfStageDraft{st.Name, int(minutes)})
	}
	if len(stages) < wfStageMin {
		stages = append(stages, wfStageDraft{tr(i18n.KeyUiPagesFocusDa11d576), 5})
	}
	workflowUI.stages = stages
	workflowUI.templateID = ""
	workflowUI.templateName = ""
	focusUI.selected = ""
	focusUI.mode = 3
}

// editorFull is workflow.rs editor_full.
func (a *App) editorFull(p *Palette, lx, ly, w float32) {
	s := &p.Scheme
	stages := workflowUI.stages
	library := a.modules()
	wide := w >= 860
	heroH := float32(196)
	if wide {
		heroH = 132
	}
	Panel(p, lx, ly, w, heroH, s.PrimaryContainer)
	Label(tr(i18n.KeyUiPagesFocusF4893f31), lx+32, ly+18, 12, s.OnPrimaryContainer, true, w-560)
	clock := formatTimerTime(int64(wfTotalMinutes(stages)) * 60)
	clockSize := float32(42)
	if wide {
		clockSize = 46
	}
	Label(clock, lx+32, ly+36, clockSize, s.OnPrimaryContainer, true, 260)
	label := wfSummary(stages)
	if strings.TrimSpace(workflowUI.templateName) != "" {
		label = fmt.Sprintf(tr(i18n.KeyUiPagesFocus0074cbf0), label, workflowUI.templateName)
	}
	sumY := ly + float32(82)
	if wide {
		sumY = ly + 96
	}
	Label(label, lx+34, sumY, 12, s.OnPrimaryContainer, false, w-72)

	startEnabled := len(stages) >= wfStageMin
	addEnabled := len(stages) < wfStageMax
	if wide {
		cy := ly + heroH/2 - 22
		gap := float32(8)
		rx := lx + w - 28 - 44
		IconButton(p, tr(i18n.KeyUiPagesFocusF6f3aa2e), rx, cy, 44, 44, "restart_alt", false, true, a.wfDraftReset)
		rx -= gap + 108
		startX := rx
		rx -= gap + 108
		addX := rx
		rx -= gap + 108
		saveX := rx
		rx -= gap + 96
		libX := rx
		heroButton(p, tr(i18n.KeyUiPagesFocusFe9e9226), libX, cy, 96, 44, "", false, true, func() {
			focusDialog.kind = fdTemplates
		})
		heroButton(p, tr(i18n.KeyUiPagesFocusFbfc58b5), saveX, cy, 108, 44, "", false, true, a.openTemplateDialog)
		heroButton(p, tr(i18n.KeyUiPagesFocus46db497b), addX, cy, 108, 44, "add", false, addEnabled, func() {
			a.openStageDialog(-1)
		})
		heroButton(p, tr(i18n.KeyUiFocusSession601e792616), startX, cy, 108, 44, "play_arrow", true, startEnabled, a.startWorkflow)
	} else {
		cy := ly + heroH - 66
		gap := float32(8)
		start := float32(w * 0.30)
		if start < 142 {
			start = 142
		}
		if start > 190 {
			start = 190
		}
		bw := (w - 56 - start - 4*gap) / 4
		heroButton(p, tr(i18n.KeyUiFocusSession601e792616), lx+28, cy, start, 44, "play_arrow", true, startEnabled, a.startWorkflow)
		heroButton(p, tr(i18n.KeyUiPagesFocus46db497b), lx+28+start+gap, cy, bw, 44, "", false, addEnabled, func() {
			a.openStageDialog(-1)
		})
		heroButton(p, tr(i18n.KeyUiPagesFocusFbfc58b5), lx+28+start+2*gap+bw, cy, bw, 44, "", false, true, a.openTemplateDialog)
		heroButton(p, tr(i18n.KeyUiPagesFocusFe9e9226), lx+28+start+3*gap+2*bw, cy, bw, 44, "", false, true, func() {
			focusDialog.kind = fdTemplates
		})
		IconButton(p, tr(i18n.KeyUiPagesFocusF6f3aa2e), lx+w-28-44, cy, 44, 44, "restart_alt", false, true, a.wfDraftReset)
	}

	cy := ly + heroH + 18
	Label(tr(i18n.KeyUiPagesFocus8bf80fc1), lx, cy, 16, s.OnSurface, true, 120)
	Label(fmt.Sprintf("%d / %d", len(stages), wfStageMax), lx+88, cy+2, 12, s.OnSurfaceVariant, false, 86)
	Button(p, tr(i18n.KeyUiPagesFocus127ef23e), lx+w-152, cy-8, 152, 38, tr(i18n.KeyUiPagesFocus127ef23e), "settings", true, true, func() {
		focusDialog.kind = fdModules
	})
	Label(tr(i18n.KeyUiPagesFocus21470f09), lx+186, cy+2, 11, s.OnSurfaceVariant, false, w-350)
	cy += 30
	for i, stage := range stages {
		a.stageRowFull(p, i, stage, len(stages), lx, cy, w)
		cy += 72
	}
	cy += 6
	Label(tr(i18n.KeyUiPagesFocus207d1aa5), lx, cy, 15, s.OnSurface, true, 100)
	Label(tr(i18n.KeyUiPagesFocusD2f8c0ac), lx+82, cy+2, 11, s.OnSurfaceVariant, false, 180)
	cy += 26
	cols := 3
	if w >= 880 {
		cols = 4
	}
	gap := float32(8)
	cw := (w - gap*float32(cols-1)) / float32(cols)
	for i, module := range library {
		cx := lx + float32(i%cols)*(cw+gap)
		ry := cy + float32(i/cols)*44
		quickChip(p, fmt.Sprintf(tr(i18n.KeyUiPagesFocus839762b2), module.Name, module.Minutes), cx, ry, cw, addEnabled, func(m goModule) func() {
			return func() {
				if err := wfAddStage(wfStageDraft{m.Name, m.Minutes}); err != nil {
					focusMsg = err.Error()
				}
			}
		}(module))
	}
	custom := len(library)
	quickChip(p, tr(i18n.KeyUiPagesFocus0d6c6691), lx+float32(custom%cols)*(cw+gap),
		cy+float32(custom/cols)*44, cw, addEnabled, func() { a.openStageDialog(-1) })
}

// stageRowFull is workflow.rs stage_row_full (ROW_H = 64).
func (a *App) stageRowFull(p *Palette, index int, stage wfStageDraft, count int, lx, ly, w float32) {
	s := &p.Scheme
	// TODO(mygo 1.0): .Background(Col(s.Surface)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(lx), style.Top(ly), style.Width(w), style.Height(64), style.Radius(20), style.Background(Col(s.Surface)))
	// TODO(mygo 1.0): .Background(Col(s.SecondaryContainer)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(lx+20), style.Top(ly+14), style.Width(36), style.Height(36), style.Radius(18), style.Background(Col(s.SecondaryContainer)))
	CenteredText(fmt.Sprintf("%d", index+1), lx+20, ly+14, 36, 36, 13, s.OnSecondaryContainer, true)
	if index+1 < count {
		// TODO(mygo 1.0): .Background(Col(s.Outline)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(lx+37.3), style.Top(ly+52), style.Width(1.4), style.Height(20), style.Background(Col(s.Outline)))
	}
	name := strings.TrimSpace(stage.Name)
	if name == "" {
		name = fmt.Sprintf(tr(i18n.KeyUiPagesFocus5ba97cfb), index+1)
	}
	editW := w - 296 - 68 - 12
	if editW < 120 {
		editW = 120
	}
	// TODO(mygo 1.0): .Width(editW + 8) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	edit := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(lx+60), style.Top(ly+4), style.Width(editW+8), style.Height(56), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiPagesFocus203692ab))
	edit.OnClick(func() {
		a.openStageDialog(index)
	})
	Label(name, lx+68, ly+11, 16, s.OnSurface, true, editW)
	Label(fmt.Sprintf(tr(i18n.KeyUiDashboardD78a80fc), stage.Minutes), lx+68, ly+37, 12, s.OnSurfaceVariant, false, editW)
	pillX := lx + w - 296
	// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(pillX), style.Top(ly+14), style.Width(176), style.Height(36), style.Radius(18), style.Background(Col(s.High)))
	rowStep(p, pillX+4, ly+16, 32, 32, false, tr(i18n.KeyUiPagesFocus0c78e06b), stage.Minutes > 1, func() {
		if err := wfNudgeStage(index, -wfStageStep); err != nil {
			focusMsg = err.Error()
		}
	})
	CenteredText(fmt.Sprintf(tr(i18n.KeyUiDashboardD78a80fc), stage.Minutes), pillX+38, ly+16, 100, 32, 12.5, s.OnSurface, true)
	rowStep(p, pillX+176-36, ly+16, 32, 32, true, tr(i18n.KeyUiPagesFocus1ece5c03), stage.Minutes < wfStageMaxMin, func() {
		if err := wfNudgeStage(index, wfStageStep); err != nil {
			focusMsg = err.Error()
		}
	})
	rowChevron(p, lx+w-108, ly+8, 28, 24, true, tr(i18n.KeyUiPagesFocusCa9d684f), index > 0, func() {
		if err := wfMoveStage(index, -1); err != nil {
			focusMsg = err.Error()
		}
	})
	rowIcon(p, lx+w-44, ly+16, 32, 32, "delete", tr(i18n.KeyUiPagesFocusCe14638f), count > wfStageMin, func() {
		if err := wfDeleteStage(index); err != nil {
			focusMsg = err.Error()
		}
	})
	rowChevron(p, lx+w-108, ly+32, 28, 24, false, tr(i18n.KeyUiPagesFocus295b33e8), index+1 < count, func() {
		if err := wfMoveStage(index, 1); err != nil {
			focusMsg = err.Error()
		}
	})
}

// runningFull is workflow.rs running_full (392px panel).
func (a *App) runningFull(p *Palette, t *goTimer, lx, ly, w float32) {
	s := &p.Scheme
	count, index, waiting := 0, 0, false
	stageName := tr(i18n.KeyUiPagesFocus4ca39faa)
	if wf := t.Workflow; wf != nil {
		count = len(wf.Stages)
		index = wf.StageIndex
		waiting = wf.Waiting
		if st := t.stage(); st != nil {
			stageName = st.Name
		}
	}
	Panel(p, lx, ly, w, 392, s.PrimaryContainer)
	CenteredText(tr(i18n.KeyUiPagesFocus702e41f8), lx+24, ly+20, w-48, 24, 13, s.OnPrimaryContainer, true)
	CenteredText(stageName, lx+24, ly+48, w-48, 40, 30, s.OnPrimaryContainer, true)
	CenteredText(formatTimerTime((t.remainingMs()+999)/1000), lx+24, ly+94, w-48, 80, 64, s.OnPrimaryContainer, true)
	CenteredText(fmt.Sprintf(tr(i18n.KeyUiPagesFocusD6a2ba12), index+1, count,
		formatTimerTime(t.ElapsedMs/1000)), lx+24, ly+178, w-48, 22, 13, s.OnPrimaryContainer, false)
	// TODO(mygo 1.0): .Background(Col(s.SecondaryContainer)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(lx+40), style.Top(ly+210), style.Width(w-80), style.Height(8), style.Radius(4), style.Background(Col(s.SecondaryContainer)))
	fill := float32(t.progress()) * (w - 80)
	if fill < 0.001 {
		fill = 0.001
	}
	// TODO(mygo 1.0): .Width(fill) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(Col(s.Primary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(lx+40), style.Top(ly+210), style.Width(fill), style.Height(8), style.Radius(4), style.Background(Col(s.Primary)))
	// TODO(mygo 1.0): .Background(Col(s.SecondaryContainer)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(lx+40), style.Top(ly+232), style.Width(w-80), style.Height(44), style.Radius(22), style.Background(Col(s.SecondaryContainer)))
	text := tr(i18n.KeyUiPagesFocusAfe1ec6b)
	switch {
	case t.Finished:
		text = tr(i18n.KeyUiPagesFocus92433bf6)
	case waiting:
		text = tr(i18n.KeyUiPagesFocusC0f04c79)
	case t.Running:
		text = tr(i18n.KeyUiPagesFocusF42ec521)
	}
	CenteredText(text, lx+40, ly+232, w-80, 44, 12.5, s.OnSecondaryContainer, true)
	active := !t.Finished
	gap := float32(8)
	top := ly + 292
	bw := (w - 80 - gap) / 2
	primaryLabel := map[string]string{"pause": tr(i18n.KeyCommonActionPause), "resume": tr(i18n.KeyCommonActionResume), "next": tr(i18n.KeyUiPagesFocus79fe3703)}[t.primaryAction()]
	if primaryLabel == "" {
		primaryLabel = tr(i18n.KeyUiFocusSession60F17fc9b7)
	}
	primaryIcon := "play_arrow"
	if t.Running {
		primaryIcon = "pause"
	}
	Button(p, primaryLabel, lx+40, top, bw, 44, primaryLabel, primaryIcon, false, active, func() {
		a.timerAction(t.ID, t.primaryAction())
	})
	heroButton(p, tr(i18n.KeyUiPagesFocus3e82065c), lx+40+bw+gap, top, bw, 44, "", false, active, func() {
		a.timerAction(t.ID, "skip")
	})
	top2 := top + 52
	bw4 := (w - 80 - 3*gap) / 4
	heroButton(p, tr(i18n.KeyUiPagesFocusC2d8b6de), lx+40, top2, bw4, 44, "", false, active, func() {
		a.timerAction(t.ID, "extend5")
	})
	heroButton(p, tr(i18n.KeyUiPagesFocusA7e8688a), lx+40+bw4+gap, top2, bw4, 44, "", false, active, func() {
		a.timerAction(t.ID, "end")
	})
	heroButton(p, tr(i18n.KeyUiPagesFocusEc9b400d), lx+40+2*(bw4+gap), top2, bw4, 44, "", false, true, func() {
		a.wfEditCopy(t.ID)
	})
	heroButton(p, tr(i18n.KeyUiPagesFocus764f6152), lx+40+3*(bw4+gap), top2, bw4, 44, "", false, true, func() {
		focusUI.mode = 3 // Action::Mode(3) also clears the selection
		focusUI.selected = ""
	})
}

// wfDraftReset is Model::workflow_draft_reset.
func (a *App) wfDraftReset() {
	workflowUI.stages = defaultWorkflowStages()
	workflowUI.templateID = ""
	workflowUI.templateName = ""
}

// ---- workflow dialogs ----

// openStageDialog is Model::workflow_open_stage; index < 0 appends.
func (a *App) openStageDialog(index int) {
	if focusDialog.kind == fdWorkflow60 {
		focusDialog.workflowReturn = fdWorkflow60
	}
	focusDialog.kind = fdStage
	focusDialog.sErr = ""
	focusDialog.sIndex = index
	if index >= 0 && index < len(workflowUI.stages) {
		focusDialog.sName = workflowUI.stages[index].Name
		focusDialog.sMins = fmt.Sprintf("%d", workflowUI.stages[index].Minutes)
	} else {
		focusDialog.sName = ""
		focusDialog.sMins = "25"
	}
}

// submitStageDialog is Model::submit_stage_dialog.
func (a *App) submitStageDialog() {
	if err := wfApplyStage(focusDialog.sIndex, focusDialog.sName, focusDialog.sMins); err != nil {
		focusDialog.sErr = err.Error()
		return
	}
	closeStageDialog60()
}

func closeStageDialog60() {
	focusDialog.kind = focusDialog.workflowReturn
	focusDialog.workflowReturn = fdNone
}

// openTemplateDialog is Model::workflow_open_save.
func (a *App) openTemplateDialog() {
	focusDialog.kind = fdTemplate
	focusDialog.tErr = ""
	focusDialog.tOverwrite = false
	name := workflowUI.templateName
	if strings.TrimSpace(name) == "" {
		name = tr(i18n.KeyUiPagesFocus305f1ba8)
	}
	focusDialog.tName = name
}

// submitTemplateDialog is Model::submit_template_dialog, remote branch.
func (a *App) submitTemplateDialog() {
	name := strings.TrimSpace(focusDialog.tName)
	if name == "" {
		focusDialog.tErr = tr(i18n.KeyUiPagesFocusD7de2dd0)
		return
	}
	if len([]rune(name)) > 60 {
		focusDialog.tErr = tr(i18n.KeyUiPagesFocus1af0db50)
		return
	}
	stages, err := wfStagePayload(workflowUI.stages)
	if err != nil {
		focusDialog.tErr = err.Error()
		return
	}
	overwrite := focusDialog.tOverwrite && workflowUI.templateID != ""
	payload := map[string]any{"name": name, "stages": stages}
	if overwrite {
		payload["id"] = workflowUI.templateID
	}
	a.command("workflowTemplateSave", payload)
	workflowUI.templateName = name
	fdClose()
}

// loadTemplate is workflow.rs load_template.
func (a *App) loadTemplate(id string) {
	for _, t := range a.templates() {
		if t.ID == id {
			stages := make([]wfStageDraft, 0, len(t.Stages))
			for _, st := range t.Stages {
				minutes := (st.Seconds + 59) / 60
				if minutes < 1 {
					minutes = 1
				}
				stages = append(stages, wfStageDraft{st.Name, int(minutes)})
			}
			workflowUI.stages = stages
			workflowUI.templateID = t.ID
			workflowUI.templateName = t.Name
			fdClose()
			return
		}
	}
}

// focusDialogs renders the timer/workflow dialogs (views.rs dialog sizes).
func (a *App) focusDialogs() {
	switch focusDialog.kind {
	case fdTimerPrefs:
		open := true
		a.dialogCard(&open, 560, 496, func(p *Palette) {
			s := &p.Scheme
			Label(tr(i18n.KeyUiPagesFocusAeabb099), 28, 24, 20, s.OnSurface, true, 450)
			IconButton(p, tr(i18n.KeyUiBackupPanel4d0b4688), 560-68, 20, 44, 44, "close", false, true, func() { open = false })
			labels := [3]string{focusDialog.pLabel0, tr(i18n.KeyUiPagesFocus1c55296e), tr(i18n.KeyUiPagesFocus5bb444c1)}
			values := [3]*string{&focusDialog.pSecs, &focusDialog.pRest, &focusDialog.pRounds}
			maxs := [3]int{6, 4, 2}
			for i := 0; i < 3; i++ {
				a.dialogField(p, 28, 88+float32(i)*84, 560-56, labels[i], values[i], maxs[i])
			}
			Chip(p, tr(i18n.KeyUiPagesFocusCa179c36), 28, 356, 196, 38, tr(i18n.KeyUiPagesFocusCa179c36), focusDialog.pUp, func() {
				focusDialog.pUp = !focusDialog.pUp
			})
			Label(tr(i18n.KeyUiPagesFocus1ca6f7c8), 28, 404, 12, s.OnSurfaceVariant, false, 560-56)
			if focusDialog.pErr != "" {
				Label(focusDialog.pErr, 28, 496-104, 12, s.Error, true, 560-56)
			}
			Button(p, tr(i18n.KeyUiPagesFocus4cd287e3), 560-248, 496-70, 96, 44, tr(i18n.KeyUiBackupPanel4d0b4688), "", true, true, func() { open = false })
			Button(p, tr(i18n.KeyUiPagesFocusA1234017), 560-140, 496-70, 112, 44, tr(i18n.KeyUiCalendarSyncFadf24db), "", false, true, a.saveTimerPrefs)
		})
		if !open {
			fdClose()
		}
	case fdStage:
		open := true
		a.dialogCard(&open, 560, 360, func(p *Palette) {
			s := &p.Scheme
			title := tr(i18n.KeyUiPagesFocus46db497b)
			nameLabel := tr(i18n.KeyUiPagesFocus74952be4)
			if focusDialog.sIndex >= 0 {
				title = tr(i18n.KeyUiPagesFocus203692ab)
				nameLabel = tr(i18n.KeyUiPagesFocusB93d62b1)
			}
			Label(title, 28, 24, 20, s.OnSurface, true, 450)
			IconButton(p, tr(i18n.KeyUiBackupPanel4d0b4688), 560-68, 20, 44, 44, "close", false, true, func() { open = false })
			a.dialogField(p, 28, 88, 560-56, nameLabel, &focusDialog.sName, 40)
			a.dialogField(p, 28, 172, 560-56, tr(i18n.KeyUiPagesFocusE1a05253), &focusDialog.sMins, 3)
			if focusDialog.sErr != "" {
				Label(focusDialog.sErr, 28, 360-104, 12, s.Error, true, 560-56)
			}
			Button(p, tr(i18n.KeyUiPagesFocusC1c8db4b), 560-248, 360-70, 96, 44, tr(i18n.KeyUiBackupPanel4d0b4688), "", true, true, func() { open = false })
			Button(p, tr(i18n.KeyUiPagesFocusC18952b5), 560-140, 360-70, 112, 44, tr(i18n.KeyUiPagesFocusC18952b5), "", false, true, a.submitStageDialog)
		})
		if !open {
			closeStageDialog60()
		}
	case fdWorkflow60:
		a.workflowDialog60()
	case fdTemplate:
		open := true
		a.dialogCard(&open, 560, 360, func(p *Palette) {
			s := &p.Scheme
			Label(tr(i18n.KeyUiPagesFocusB6ac29c0), 28, 24, 20, s.OnSurface, true, 450)
			IconButton(p, tr(i18n.KeyUiBackupPanel4d0b4688), 560-68, 20, 44, 44, "close", false, true, func() { open = false })
			a.dialogField(p, 28, 88, 560-56, tr(i18n.KeyUiPagesFocusBbc511d0), &focusDialog.tName, 60)
			if workflowUI.templateID != "" {
				Chip(p, tr(i18n.KeyUiPagesFocusE4d938ac), 28, 176, 176, 40, tr(i18n.KeyUiPagesFocusE4d938ac), focusDialog.tOverwrite, func() {
					focusDialog.tOverwrite = !focusDialog.tOverwrite
				})
				hint := tr(i18n.KeyUiPagesFocus49106c30)
				if focusDialog.tOverwrite {
					hint = tr(i18n.KeyUiPagesFocus47efe205)
				}
				Label(hint, 28, 226, 12, s.OnSurfaceVariant, false, 560-56)
			}
			if focusDialog.tErr != "" {
				Label(focusDialog.tErr, 28, 360-104, 12, s.Error, true, 560-56)
			}
			Button(p, tr(i18n.KeyUiPagesFocusAe7ac181), 560-248, 360-70, 96, 44, tr(i18n.KeyUiBackupPanel4d0b4688), "", true, true, func() { open = false })
			Button(p, tr(i18n.KeyUiPagesFocusFbfc58b5), 560-140, 360-70, 112, 44, tr(i18n.KeyUiPagesFocusFbfc58b5), "", false, true, a.submitTemplateDialog)
		})
		if !open {
			fdClose()
		}
	case fdTemplates:
		a.templatesDialog()
	case fdModules:
		a.modulesDialog()
	case fdModuleEdit:
		a.moduleEditDialog()
	}
}

// dialogCard is the shared 560-wide dialog surface (views.rs dialog panel).
func (a *App) dialogCard(open *bool, dw, dh float32, build func(p *Palette)) {
	p := &a.Palette
	dialogBaseCompat(open, a.requestRebuild, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(style.Background(AlphaCol(0, 0.5)))
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(style.Width(dw)).Style(style.Height(dh))
		if a.Shell60 {
			t := theme60(p)
			modalSurface60(&panel, &t)
			modalMotion60(&t, &backdrop, &panel)
		} else {
			overlayStyle(&panel, p)
		}
		panel.Children(func() { build(p) })
	})
}

// dialogField is the 68px input field of views.rs dialog: high fill, radius 12,
// 11px primary label, 15px value input.
const dialogFieldHeight float32 = 68

func (a *App) dialogField(p *Palette, x, y, w float32, label string, value *string, max int) {
	a.dialogFieldInput(p, x, y, w, label, value, max, false, false)
}

func (a *App) dialogFieldInput(p *Palette, x, y, w float32, label string, value *string, max int, password, disabled bool) {
	s := &p.Scheme
	field := ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(dialogFieldHeight))
	surfaceStyle(&field, p, s.Container, FieldRadius)
	valSig := ui.NewSignal(*value)
	ui.Effect(func() { *value = valSig.Get() })
	ti := ui.TextInputBase(valSig).MaxLength(max)
	if password {
		ti.Password(true)
	}
	input := ti.Style(style.Position(style.Absolute), style.Left(x+14), style.Top(y+26), style.Width(w-28), style.Height(36), style.Font(UIFont), style.FontSize(14), style.TextColor(Col(s.OnSurface))).Label(label)
	if disabled {
		input.Disabled(true)
	}
	// Built on every frame, transparent while unfocused: inserting this box on
	// focus shifted the identity of the panel's later children and dropped the
	// press already bound to the dialog's buttons (kit.go FieldOutline).
	FieldOutline(x, y, w, dialogFieldHeight, 12, input.Focused(), s.Primary)
	Label(label, x+14, y+8, 12, s.OnSurfaceVariant, true, w-28)
}

// templatesDialog is views.rs templates_dialog.
func (a *App) templatesDialog() {
	p := &a.Palette
	s := &p.Scheme
	templates := a.templates()
	shown := len(templates)
	if shown > 16 {
		shown = 16
	}
	rows := (shown + 1) / 2
	_, wh := winSize()
	dh := 100 + float32(rows)*58 + 76
	if dh < 250 {
		dh = 250
	}
	if dh > wh-40 {
		dh = wh - 40
	}
	const dw = float32(620)
	open := true
	a.dialogCard(&open, dw, dh, func(p *Palette) {
		Label(tr(i18n.KeyUiFocusSession607f95651e), 28, 24, 20, s.OnSurface, true, dw-110)
		IconButton(p, tr(i18n.KeyUiPagesFocus5bd81fbc), dw-68, 20, 44, 44, "close", false, true, func() { open = false })
		hint := tr(i18n.KeyUiPagesFocusE5b2c2ba)
		if len(templates) == 0 {
			hint = tr(i18n.KeyUiPagesFocus08e05b0d)
		}
		Label(hint, 28, 74, 13, s.OnSurfaceVariant, false, dw-56)
		if len(templates) == 0 {
			Label(tr(i18n.KeyUiPagesFocusF772bfb7), 28, 126, 15, s.OnSurface, false, dw-56)
			return
		}
		cw := (dw - 64) / 2
		// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		for i, t := range templates {
			if i >= 16 {
				break
			}
			cx := 28 + float32(i%2)*(cw+8)
			cy := 104 + float32(i/2)*58
			// TODO(mygo 1.0): .Left(cx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(cy) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(cx), style.Top(cy), style.Width(cw), style.Height(50), style.Radius(14), style.Background(Col(s.High)))
			Label(t.Name, cx+14, cy+6, 15, s.OnSurface, true, cw-160)
			Label(wfSummaryOf(t.Stages), cx+14, cy+28, 11, s.OnSurfaceVariant, false, cw-160)
			Button(p, tr(i18n.KeyUiPagesFocus3363f372), cx+cw-136, cy+7, 76, 36, tr(i18n.KeyUiPagesFocus3363f372), "", true, true, func() {
				a.loadTemplate(t.ID)
				if a.Shell60 {
					a.openWorkflow60(nil)
				}
			})
			IconButton(p, tr(i18n.KeyUiPagesFocusB31745bd), cx+cw-52, cy+7, 40, 36, "delete", false, true, func() {
				a.command("workflowTemplateDelete", t.ID)
			})
		}
		Button(p, tr(i18n.KeyUiPagesFocusEfd89135), dw-140, dh-62, 112, 44, tr(i18n.KeyCommonActionClose), "", true, true, func() { open = false })
	})
	if !open {
		fdClose()
	}
}

// wfSummaryOf formats a native template's stage list.
func wfSummaryOf(stages []goStage) string {
	total := int64(0)
	for _, st := range stages {
		total += st.Seconds
	}
	return fmt.Sprintf(tr(i18n.KeyUiPagesFocusFae9d8e2), (total+59)/60, len(stages))
}

// modulesDialog is tool_preferences.rs modules_dialog (640×480).
func (a *App) modulesDialog() {
	c := ui.Current()
	p := &a.Palette
	s := &p.Scheme
	// TODO(mygo 1.0): c.Size() returns a ui.Reader[ui.Size] (.Get().Width, .Get().Height) in 1.0: read it with Get in a binding to follow it
	_sz := c.Size().Get()
	width, height := _sz.Width, _sz.Height
	dw, dh := min(float32(640), width-24), min(float32(420), height-24)
	t := theme60(p)
	library := a.modules()
	pages := (len(library) + 7) / 8
	if pages < 1 {
		pages = 1
	}
	if focusUI.modulePage > pages-1 {
		focusUI.modulePage = pages - 1
	}
	page := focusUI.modulePage
	open := true
	a.dialogCard(&open, dw, dh, func(p *Palette) {
		Label(tr(i18n.KeyUiPagesFocus212828a7), 28, 24, 20, s.OnSurface, true, 280)
		Button60(&t, tr(i18n.KeyUiPagesFocus8ce7f5cd), dw-182, 18, 112, 32, tr(i18n.KeyUiPagesFocus8ce7f5cd), "add", 0, len(library) < 24, func() {
			a.openModuleDialog(-1)
		})
		IconButton(p, tr(i18n.KeyUiPagesFocus5ad0c232), dw-72, 20, 44, 44, "close", false, true, func() { open = false })
		Label(tr(i18n.KeyUiPagesFocus1562be80), 28, 74, 13, s.OnSurfaceVariant, false, dw-56)
		cw := (dw - 64) / 2
		// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		for index, module := range library {
			if index < page*8 || index >= page*8+8 {
				continue
			}
			cell := index - page*8
			cx := 28 + float32(cell%2)*(cw+8)
			cy := 97 + float32(cell/2)*57
			// TODO(mygo 1.0): .Left(cx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(cy) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Width(cw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(cx), style.Top(cy), style.Width(cw), style.Height(49), style.Radius(10), style.Background(Col(t.inset)))
			Label(module.Name, cx+14, cy+7, 15, s.OnSurface, true, cw-106)
			Label(fmt.Sprintf(tr(i18n.KeyUiDashboardD78a80fc), module.Minutes), cx+14, cy+27, 11, s.OnSurfaceVariant, false, cw-106)
			IconButton(p, tr(i18n.KeyUiPagesFocus41610ea6), cx+cw-86, cy+6, 36, 36, "settings", false, true, func() {
				a.openModuleDialog(index)
			})
			IconButton(p, tr(i18n.KeyUiPagesFocusA73ecd87), cx+cw-46, cy+8, 36, 40, "delete", false, true, func() {
				a.removeModule(index)
			})
		}
		if len(library) == 0 {
			CenteredText(tr(i18n.KeyUiPagesFocusA2d65cab), 28, 178, dw-56, 44, 16, s.OnSurfaceVariant, false)
		}
		Button(p, tr(i18n.KeyUiExtensions20B41561d8), 28, dh-68, 100, 40, tr(i18n.KeyUiExtensions20B41561d8), "", true, page > 0, func() {
			focusUI.modulePage = page - 1
		})
		CenteredText(fmt.Sprintf("%d / %d", page+1, pages), 140, dh-68, 88, 40, 13, s.OnSurfaceVariant, false)
		Button(p, tr(i18n.KeyUiExtensions2067a246a3), 240, dh-68, 100, 40, tr(i18n.KeyUiExtensions2067a246a3), "", true, page+1 < pages, func() {
			focusUI.modulePage = page + 1
		})
		Button60(&t, tr(i18n.KeyUiPagesFocus90536ce4), dw-124, dh-57, 96, 36, tr(i18n.KeyUiOverview33246f6a), "", 0, true, func() { open = false })
	})
	if !open {
		closeStageDialog60()
	}
}

// openModuleDialog is tool_preferences.rs edit_module; index < 0 creates.
func (a *App) openModuleDialog(index int) {
	focusDialog.kind = fdModuleEdit
	focusDialog.mErr = ""
	focusDialog.mIndex = index
	focusDialog.mName = ""
	focusDialog.mMins = "10"
	if index >= 0 {
		if library := a.modules(); index < len(library) {
			focusDialog.mName = library[index].Name
			focusDialog.mMins = fmt.Sprintf("%d", library[index].Minutes)
		}
	}
}

// saveModule is tool_preferences.rs save_module; edits go through WorkflowModules.
func (a *App) saveModule() {
	name := strings.TrimSpace(focusDialog.mName)
	var mins int
	if _, err := fmt.Sscanf(strings.TrimSpace(focusDialog.mMins), "%d", &mins); err != nil {
		focusDialog.mErr = tr(i18n.KeyUiPagesFocusE3827d09)
		return
	}
	if name == "" || mins < 1 || mins > 240 {
		focusDialog.mErr = tr(i18n.KeyUiPagesFocusE10d5341)
		return
	}
	list := make([]map[string]any, 0, len(a.modules())+1)
	for _, m := range a.modules() {
		list = append(list, map[string]any{"id": m.ID, "name": m.Name, "minutes": m.Minutes, "kind": m.Kind})
	}
	if focusDialog.mIndex >= 0 {
		if focusDialog.mIndex >= len(list) {
			focusDialog.mErr = tr(i18n.KeyUiPagesFocusA95f8923)
			return
		}
		list[focusDialog.mIndex]["name"] = name
		list[focusDialog.mIndex]["minutes"] = mins
	} else {
		if len(list) >= 24 {
			focusDialog.mErr = tr(i18n.KeyUiPagesFocus0ef40c29)
			return
		}
		list = append(list, map[string]any{
			"id": fmt.Sprintf("user-%d", nanoStamp()), "name": name, "minutes": mins, "kind": 5})
	}
	a.pushNative("WorkflowModules", list)
	focusDialog.kind = fdModules
}

// removeModule is tool_preferences.rs remove_module.
func (a *App) removeModule(index int) {
	list := make([]map[string]any, 0, len(a.modules()))
	for i, m := range a.modules() {
		if i != index {
			list = append(list, map[string]any{"id": m.ID, "name": m.Name, "minutes": m.Minutes, "kind": m.Kind})
		}
	}
	a.pushNative("WorkflowModules", list)
}

// moduleEditDialog is views.rs dialog for DialogKind::WorkflowModule (340px).
func (a *App) moduleEditDialog() {
	p := &a.Palette
	s := &p.Scheme
	open := true
	a.dialogCard(&open, 560, 340, func(p *Palette) {
		title := tr(i18n.KeyUiPagesFocus8ce7f5cd)
		if focusDialog.mIndex >= 0 {
			title = tr(i18n.KeyUiPagesFocus41610ea6)
		}
		Label(title, 28, 24, 20, s.OnSurface, true, 450)
		IconButton(p, tr(i18n.KeyUiBackupPanel4d0b4688), 560-68, 20, 44, 44, "close", false, true, func() { open = false })
		a.dialogField(p, 28, 88, 560-56, tr(i18n.KeyUiPagesFocus91d4dffe), &focusDialog.mName, 40)
		a.dialogField(p, 28, 172, 560-56, tr(i18n.KeyUiPagesFocus791ff39b), &focusDialog.mMins, 3)
		if focusDialog.mErr != "" {
			Label(focusDialog.mErr, 28, 340-104, 12, s.Error, true, 560-56)
		}
		Button(p, tr(i18n.KeyUiPagesFocusDe3162b7), 560-248, 340-70, 96, 44, tr(i18n.KeyUiBackupPanel4d0b4688), "", true, true, func() { open = false })
		Button(p, tr(i18n.KeyUiPagesFocusBe2e5012), 560-140, 340-70, 112, 44, tr(i18n.KeyUiCalendarSyncFadf24db), "", false, true, a.saveModule)
	})
	if !open {
		focusDialog.kind = fdModules
	}
}
