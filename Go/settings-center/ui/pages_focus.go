// 计时、工作流数据与编辑弹窗。
package ui

import (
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
		return "已完成"
	}
	if t.Mode == "workflow" {
		index, total, waiting := 0, 0, false
		stage := "阶段"
		if w := t.Workflow; w != nil {
			index, total, waiting = w.StageIndex, len(w.Stages), w.Waiting
			if st := t.stage(); st != nil {
				stage = st.Name
			}
		}
		state := ""
		switch {
		case waiting:
			state = "等待下一阶段"
		case t.Running:
			state = stage
		default:
			state = stage + " · 已暂停"
		}
		return fmt.Sprintf("流程 · 第 %d / %d 阶段 · %s", index+1, total, state)
	}
	var phase string
	switch {
	case t.Mode == "pomodoro":
		name := "休息"
		if t.Phase == "focus" {
			name = "专注"
		}
		phase = fmt.Sprintf("%s · 第 %d / %d 轮", name, t.Round, t.Rounds)
	case t.Mode == "stopwatch":
		phase = "正向计时"
	default:
		phase = "倒计时"
	}
	if t.Running {
		return phase
	}
	return phase + " · 已暂停"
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
	return []wfStageDraft{{"专注", 25}, {"休息", 5}, {"复盘", 10}}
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

func wfDeleteStage(index int) error {
	if index < 0 || index >= len(workflowUI.stages) {
		return fmt.Errorf("阶段不存在")
	}
	if len(workflowUI.stages) <= wfStageMin {
		return fmt.Errorf("流程至少需要 %d 个阶段", wfStageMin)
	}
	workflowUI.stages = append(workflowUI.stages[:index], workflowUI.stages[index+1:]...)
	return nil
}

func wfMoveStage(index, delta int) error {
	if index < 0 || index >= len(workflowUI.stages) {
		return fmt.Errorf("阶段不存在")
	}
	target := index + delta
	if target < 0 {
		return fmt.Errorf("已经是第一个阶段")
	}
	if target >= len(workflowUI.stages) {
		return fmt.Errorf("已经是最后一个阶段")
	}
	stages := workflowUI.stages
	stages[index], stages[target] = stages[target], stages[index]
	return nil
}

func wfNudgeStage(index, delta int) error {
	if index < 0 || index >= len(workflowUI.stages) {
		return fmt.Errorf("阶段不存在")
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
		return fmt.Errorf("流程总时长不能超过 24 小时")
	}
	workflowUI.stages[index].Minutes = next
	return nil
}

// wfApplyStage is workflow.rs apply_stage; index < 0 appends.
func wfApplyStage(index int, name, minutes string) error {
	var mins int
	if _, err := fmt.Sscanf(strings.TrimSpace(minutes), "%d", &mins); err != nil {
		return fmt.Errorf("分钟需要 1–240 的数字")
	}
	if mins < 1 || mins > wfStageMaxMin {
		return fmt.Errorf("分钟需要 1–240")
	}
	name = strings.TrimSpace(name)
	if len([]rune(name)) > 40 {
		return fmt.Errorf("阶段名称不能超过 40 字")
	}
	for _, r := range name {
		if unicode.IsControl(r) {
			return fmt.Errorf("阶段名称不能超过 40 字")
		}
	}
	others := 0
	for i, s := range workflowUI.stages {
		if i != index {
			others += s.Minutes
		}
	}
	if others+mins > wfTotalMaxMin {
		return fmt.Errorf("流程总时长不能超过 24 小时")
	}
	if index >= 0 && index < len(workflowUI.stages) {
		if name == "" {
			name = fmt.Sprintf("阶段 %d", index+1)
		}
		workflowUI.stages[index] = wfStageDraft{name, mins}
		return nil
	}
	if len(workflowUI.stages) >= wfStageMax {
		return fmt.Errorf("流程最多 %d 个阶段", wfStageMax)
	}
	if name == "" {
		name = fmt.Sprintf("阶段 %d", len(workflowUI.stages)+1)
	}
	workflowUI.stages = append(workflowUI.stages, wfStageDraft{name, mins})
	return nil
}

// wfStagePayload is workflow.rs stage_payload, the timerCreate/template stages array.
func wfStagePayload(stages []wfStageDraft) ([]map[string]any, error) {
	if len(stages) < wfStageMin || len(stages) > wfStageMax {
		return nil, fmt.Errorf("流程需要 %d 到 %d 个阶段", wfStageMin, wfStageMax)
	}
	out := make([]map[string]any, 0, len(stages))
	total := 0
	for i, s := range stages {
		if s.Minutes < 1 || s.Minutes > wfStageMaxMin {
			return nil, fmt.Errorf("第 %d 个阶段需要 1–240 分钟", i+1)
		}
		total += s.Minutes
		name := strings.TrimSpace(s.Name)
		if len([]rune(name)) > 40 {
			return nil, fmt.Errorf("阶段名称不能超过 40 字")
		}
		for _, r := range name {
			if unicode.IsControl(r) {
				return nil, fmt.Errorf("阶段名称不能超过 40 字")
			}
		}
		if name == "" {
			name = fmt.Sprintf("阶段 %d", i+1)
		}
		out = append(out, map[string]any{"name": name, "seconds": int64(s.Minutes) * 60})
	}
	if total > wfTotalMaxMin {
		return nil, fmt.Errorf("流程总时长不能超过 24 小时")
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
			{"builtin-thinking", "整理思路", 5, 0},
			{"builtin-focus", "专注", 25, 1},
			{"builtin-rest", "休息", 5, 2},
			{"builtin-review", "复盘", 10, 3},
			{"builtin-move", "活动一下", 3, 4},
			{"builtin-custom", "自定义", 10, 5},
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

// openTimerPrefs is tool_preferences.rs edit_timer_preferences.
func (a *App) openTimerPrefs() {
	focusDialog.kind = fdTimerPrefs
	focusDialog.pErr = ""
	focusDialog.pUp = a.pref("FocusCountUp") == true
	if focusUI.mode == 0 {
		focusDialog.pLabel0 = "专注时长 · 秒"
	} else {
		focusDialog.pLabel0 = "倒计时时长 · 秒"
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
		focusDialog.pErr = "请填写整数"
		return
	}
	limit := 86400
	if focusUI.mode == 0 {
		limit = 14400
	}
	if secs == 0 || secs > limit {
		focusDialog.pErr = "计时时长超出范围：番茄钟最多 4 小时，倒计时最多 24 小时。"
		return
	}
	if rest < 1 || rest > 3600 || rounds < 1 || rounds > 16 {
		focusDialog.pErr = "休息时长需要 1–3600 秒，轮数需要 1–16。"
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

// startWorkflow is Model::start_workflow (workflow.rs start_payload).
func (a *App) startWorkflow() {
	stages, err := wfStagePayload(workflowUI.stages)
	if err != nil {
		focusMsg = err.Error()
		return
	}
	name := strings.TrimSpace(workflowUI.templateName)
	if name == "" {
		name = "流程编排"
	} else if r := []rune(name); len(r) > 60 {
		name = string(r[:60])
	}
	payload := map[string]any{"mode": "workflow", "name": name, "stages": stages}
	if workflowUI.templateID != "" {
		payload["templateId"] = workflowUI.templateID
	}
	a.sendTimerCreate(payload)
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
		name = "我的流程"
	}
	focusDialog.tName = name
}

// submitTemplateDialog is Model::submit_template_dialog, remote branch.
func (a *App) submitTemplateDialog() {
	name := strings.TrimSpace(focusDialog.tName)
	if name == "" {
		focusDialog.tErr = "请填写模板名称"
		return
	}
	if len([]rune(name)) > 60 {
		focusDialog.tErr = "模板名称不能超过 60 字"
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
		a.dialogCard(560, 496, fdClose, func(p *Palette, dismiss func()) {
			s := &p.Scheme
			Label("计时参数", 28, 24, 20, s.OnSurface, true, 450)
			IconButton(p, "取消", 560-68, 20, 44, 44, "close", false, true, dismiss)
			labels := [3]string{focusDialog.pLabel0, "番茄钟休息时长 · 秒", "番茄钟轮数 · 1–16"}
			values := [3]*string{&focusDialog.pSecs, &focusDialog.pRest, &focusDialog.pRounds}
			maxs := [3]int{6, 4, 2}
			for i := 0; i < 3; i++ {
				a.dialogField(p, 28, 88+float32(i)*84, 560-56, labels[i], values[i], maxs[i])
			}
			Chip(p, "番茄钟正向计时", 28, 356, 196, 38, "番茄钟正向计时", focusDialog.pUp, func() {
				focusDialog.pUp = !focusDialog.pUp
			})
			Label("时长参数用于下一次新建计时。", 28, 404, 12, s.OnSurfaceVariant, false, 560-56)
			if focusDialog.pErr != "" {
				Label(focusDialog.pErr, 28, 496-104, 12, s.Error, true, 560-56)
			}
			Button(p, "取消计时参数", 560-248, 496-70, 96, 44, "取消", "", true, true, dismiss)
			Button(p, "保存计时参数", 560-140, 496-70, 112, 44, "保存", "", false, true, a.saveTimerPrefs)
		})
	case fdStage:
		a.dialogCard(560, 360, closeStageDialog60, func(p *Palette, dismiss func()) {
			s := &p.Scheme
			title := "添加阶段"
			nameLabel := "阶段名称 · 留空自动命名"
			if focusDialog.sIndex >= 0 {
				title = "编辑阶段"
				nameLabel = "阶段名称"
			}
			Label(title, 28, 24, 20, s.OnSurface, true, 450)
			IconButton(p, "取消", 560-68, 20, 44, 44, "close", false, true, dismiss)
			a.dialogField(p, 28, 88, 560-56, nameLabel, &focusDialog.sName, 40)
			a.dialogField(p, 28, 172, 560-56, "分钟 · 1–240", &focusDialog.sMins, 3)
			if focusDialog.sErr != "" {
				Label(focusDialog.sErr, 28, 360-104, 12, s.Error, true, 560-56)
			}
			Button(p, "取消阶段", 560-248, 360-70, 96, 44, "取消", "", true, true, dismiss)
			Button(p, "保存阶段", 560-140, 360-70, 112, 44, "保存阶段", "", false, true, a.submitStageDialog)
		})
	case fdWorkflow60:
		a.workflowDialog60()
	case fdTemplate:
		a.dialogCard(560, 360, fdClose, func(p *Palette, dismiss func()) {
			s := &p.Scheme
			Label("保存流程模板", 28, 24, 20, s.OnSurface, true, 450)
			IconButton(p, "取消", 560-68, 20, 44, 44, "close", false, true, dismiss)
			a.dialogField(p, 28, 88, 560-56, "模板名称", &focusDialog.tName, 60)
			if workflowUI.templateID != "" {
				Chip(p, "覆盖已加载模板", 28, 176, 176, 40, "覆盖已加载模板", focusDialog.tOverwrite, func() {
					focusDialog.tOverwrite = !focusDialog.tOverwrite
				})
				hint := "不覆盖时，会另存为一个新模板。"
				if focusDialog.tOverwrite {
					hint = "保存后更新当前模板；正在运行的流程实例不受影响。"
				}
				Label(hint, 28, 226, 12, s.OnSurfaceVariant, false, 560-56)
			}
			if focusDialog.tErr != "" {
				Label(focusDialog.tErr, 28, 360-104, 12, s.Error, true, 560-56)
			}
			Button(p, "取消模板", 560-248, 360-70, 96, 44, "取消", "", true, true, dismiss)
			Button(p, "保存模板", 560-140, 360-70, 112, 44, "保存模板", "", false, true, a.submitTemplateDialog)
		})
	case fdTemplates:
		a.templatesDialog()
	case fdModules:
		a.modulesDialog()
	case fdModuleEdit:
		a.moduleEditDialog()
	}
}

// dialogCard is the shared 560-wide dialog surface (views.rs dialog panel).
// 在 MyGo 1.0 保留模式下必须将真实关闭回调注入 dismiss，确保点击取消/×/遮罩/Esc 均可立即关闭弹窗。
func (a *App) dialogCard(dw, dh float32, onDismiss func(), build func(p *Palette, dismiss func())) {
	p := &a.Palette
	open := true
	dismiss := func() {
		open = false
		if onDismiss != nil {
			onDismiss()
		}
		a.requestRebuild()
	}
	dialogBaseCompat(&open, dismiss, func(backdrop, panel ui.Element) {
		backdrop.Style(style.Background(AlphaCol(0, 0.5)))
		panel.Style(style.Width(dw)).Style(style.Height(dh))

		t := theme60(p)
		modalSurface60(&panel, &t)
		modalMotion60(&t, &backdrop, &panel)

		panel.Children(func() { build(p, dismiss) })
	})
}

// dialogField is the 68px input field of views.rs dialog: high fill, radius 12,
// 11px primary label, 15px value input.
const dialogFieldHeight float32 = 68

func (a *App) dialogField(p *Palette, x, y, w float32, label string, value *string, max int) {
	a.dialogFieldInput(p, x, y, w, label, value, max, false, false)
}

func (a *App) dialogFieldInput(p *Palette, x, y, w float32, label string, value *string, max int, password, disabled bool) {
	t := theme60(p)
	ui.Box().Style(
		style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(dialogFieldHeight),
		style.Radius(10), style.Background(Col(t.inset)), style.BorderWidth(1), hairline60(&t),
	).IgnoreInput(true)
	valSig := ui.NewSignal(*value)
	ui.Effect(func() { *value = valSig.Get() })
	ti := ui.TextInputBase(valSig).MaxLength(max)
	if password {
		ti.Password(true)
	}
	input := ti.Style(
		style.Position(style.Absolute), style.Left(x+14), style.Top(y+26), style.Width(w-28), style.Height(34),
		style.Font(UIFont), style.FontSize(14), style.TextColor(Col(t.text)),
		style.Background(style.Transparent), style.BorderWidth(0),
	).Label(label)
	if disabled {
		input.Disabled(true)
	}
	FieldOutline(x, y, w, dialogFieldHeight, 10, input.Focused(), t.blue)
	label60(label, x+14, y+8, 11.5, t.secondary, 500, w-28).IgnoreInput(true)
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
	a.dialogCard(dw, dh, fdClose, func(p *Palette, dismiss func()) {
		Label("流程模板", 28, 24, 20, s.OnSurface, true, dw-110)
		IconButton(p, "关闭模板库", dw-68, 20, 44, 44, "close", false, true, dismiss)
		hint := "加载会复制成当前草稿；删除不影响正在运行的流程。"
		if len(templates) == 0 {
			hint = "还没有保存的模板。"
		}
		Label(hint, 28, 74, 13, s.OnSurfaceVariant, false, dw-56)
		if len(templates) == 0 {
			Label("编排好阶段后，点「保存为模板」即可在这里复用。", 28, 126, 15, s.OnSurface, false, dw-56)
			Button(p, "关闭模板", dw-140, dh-62, 112, 44, "关闭", "", true, true, dismiss)
			return
		}
		cw := (dw - 64) / 2
		for i, t := range templates {
			if i >= 16 {
				break
			}
			cx := 28 + float32(i%2)*(cw+8)
			cy := 104 + float32(i/2)*58
			ui.Box().Style(style.Position(style.Absolute), style.Left(cx), style.Top(cy), style.Width(cw), style.Height(50), style.Radius(14), style.Background(Col(s.High)))
			Label(t.Name, cx+14, cy+6, 15, s.OnSurface, true, cw-160)
			Label(wfSummaryOf(t.Stages), cx+14, cy+28, 11, s.OnSurfaceVariant, false, cw-160)
			Button(p, "加载", cx+cw-136, cy+7, 76, 36, "加载", "", true, true, func() {
				a.loadTemplate(t.ID)

				a.openWorkflow60(nil)

			})
			IconButton(p, "删除模板", cx+cw-52, cy+7, 40, 36, "delete", false, true, func() {
				a.command("workflowTemplateDelete", t.ID)
			})
		}
		Button(p, "关闭模板", dw-140, dh-62, 112, 44, "关闭", "", true, true, dismiss)
	})
}

// wfSummaryOf formats a native template's stage list.
func wfSummaryOf(stages []goStage) string {
	total := int64(0)
	for _, st := range stages {
		total += st.Seconds
	}
	return fmt.Sprintf("共 %d 分钟 · %d 个阶段", (total+59)/60, len(stages))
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
	a.dialogCard(dw, dh, closeStageDialog60, func(p *Palette, dismiss func()) {
		Label("流程模块库", 28, 24, 20, s.OnSurface, true, 280)
		Button60(&t, "新建模块", dw-182, 18, 112, 32, "新建模块", "add", 0, len(library) < 24, func() {
			a.openModuleDialog(-1)
		})
		IconButton(p, "关闭模块库", dw-72, 20, 44, 44, "close", false, true, dismiss)
		Label("供编排流程时快速添加的阶段", 28, 74, 13, s.OnSurfaceVariant, false, dw-56)
		cw := (dw - 64) / 2
		for index, module := range library {
			if index < page*8 || index >= page*8+8 {
				continue
			}
			cell := index - page*8
			cx := 28 + float32(cell%2)*(cw+8)
			cy := 97 + float32(cell/2)*57
			ui.Box().Style(style.Position(style.Absolute), style.Left(cx), style.Top(cy), style.Width(cw), style.Height(49), style.Radius(10), style.Background(Col(t.inset)))
			Label(module.Name, cx+14, cy+7, 15, s.OnSurface, true, cw-106)
			Label(fmt.Sprintf("%d 分钟", module.Minutes), cx+14, cy+27, 11, s.OnSurfaceVariant, false, cw-106)
			IconButton(p, "编辑模块", cx+cw-86, cy+6, 36, 36, "settings", false, true, func() {
				a.openModuleDialog(index)
			})
			IconButton(p, "删除模块", cx+cw-46, cy+8, 36, 40, "delete", false, true, func() {
				a.removeModule(index)
			})
		}
		if len(library) == 0 {
			CenteredText("模块库为空，可以新建一个模块。", 28, 178, dw-56, 44, 16, s.OnSurfaceVariant, false)
		}
		Button(p, "上一页", 28, dh-68, 100, 40, "上一页", "", true, page > 0, func() {
			focusUI.modulePage = page - 1
		})
		CenteredText(fmt.Sprintf("%d / %d", page+1, pages), 140, dh-68, 88, 40, 13, s.OnSurfaceVariant, false)
		Button(p, "下一页", 240, dh-68, 100, 40, "下一页", "", true, page+1 < pages, func() {
			focusUI.modulePage = page + 1
		})
		Button60(&t, "完成模块库", dw-124, dh-57, 96, 36, "完成", "", 0, true, dismiss)
	})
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
		focusDialog.mErr = "时长需要填写整数分钟"
		return
	}
	if name == "" || mins < 1 || mins > 240 {
		focusDialog.mErr = "请填写模块名称和 1–240 分钟的时长"
		return
	}
	list := make([]map[string]any, 0, len(a.modules())+1)
	for _, m := range a.modules() {
		list = append(list, map[string]any{"id": m.ID, "name": m.Name, "minutes": m.Minutes, "kind": m.Kind})
	}
	if focusDialog.mIndex >= 0 {
		if focusDialog.mIndex >= len(list) {
			focusDialog.mErr = "模块不存在"
			return
		}
		list[focusDialog.mIndex]["name"] = name
		list[focusDialog.mIndex]["minutes"] = mins
	} else {
		if len(list) >= 24 {
			focusDialog.mErr = "模块库最多保存 24 个模块"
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
	a.dialogCard(560, 340, func() { focusDialog.kind = fdModules }, func(p *Palette, dismiss func()) {
		title := "新建模块"
		if focusDialog.mIndex >= 0 {
			title = "编辑模块"
		}
		Label(title, 28, 24, 20, s.OnSurface, true, 450)
		IconButton(p, "取消", 560-68, 20, 44, 44, "close", false, true, dismiss)
		a.dialogField(p, 28, 88, 560-56, "模块名称", &focusDialog.mName, 40)
		a.dialogField(p, 28, 172, 560-56, "时长 · 分钟", &focusDialog.mMins, 3)
		if focusDialog.mErr != "" {
			Label(focusDialog.mErr, 28, 340-104, 12, s.Error, true, 560-56)
		}
		Button(p, "取消模块", 560-248, 340-70, 96, 44, "取消", "", true, true, dismiss)
		Button(p, "保存模块", 560-140, 340-70, 112, 44, "保存", "", false, true, a.saveModule)
	})
}
