package ui

import (
	"fmt"
	"strings"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// islandHotkeyActionSpec 与 C++ Cpp/island-core/src/hotkey_engine.h::kActionTable 保持 1:1 契约同步。
type islandHotkeyActionSpec struct {
	ID            string
	Title         string
	Detail        string
	DefaultHotkey string
}

var islandHotkeyActions60 = []islandHotkeyActionSpec{
	{ID: "toggleTier", Title: "展开/收起灵动岛", Detail: "快速展开或收起当前灵动岛卡片", DefaultHotkey: "Ctrl+Alt+F7"},
	{ID: "toggleVisibility", Title: "显示/隐藏灵动岛", Detail: "切换灵动岛窗口显示或隐藏状态", DefaultHotkey: "Ctrl+Alt+F9"},
	{ID: "cycleActivity", Title: "切换灵动岛活动", Detail: "在已启用的灵动岛活动卡片之间轮换", DefaultHotkey: "Ctrl+Alt+F10"},
	{ID: "exitApp", Title: "退出点屿", Detail: "安全退出点屿主程序与托盘驻留", DefaultHotkey: "Ctrl+Alt+F11"},
	{ID: "openClipboard", Title: "剪贴板历史", Detail: "呼出灵动岛剪贴板历史扩展卡片", DefaultHotkey: ""},
	{ID: "openFileShelf", Title: "文件暂存架", Detail: "呼出灵动岛文件暂存架随时取用", DefaultHotkey: ""},
	{ID: "approveAiSession", Title: "批准 AI 会话", Detail: "一键批准等待确认的 AI 会话请求", DefaultHotkey: ""},
	{ID: "rejectAiSession", Title: "拒绝 AI 会话", Detail: "一键拒绝等待确认的 AI 会话请求", DefaultHotkey: ""},
	{ID: "toggleFocusTimer", Title: "开始/暂停专注计时", Detail: "切换首个专注计时器的运行与暂停", DefaultHotkey: ""},
	{ID: "joinActiveMeeting", Title: "快速入会", Detail: "打开当前日程倒计时关联的会议链接", DefaultHotkey: ""},
	{ID: "toggleWidgetPeek", Title: "顶层速览桌面小组件", Detail: "一键在任意应用窗口之上浮现桌面小组件", DefaultHotkey: ""},
}

type hotkeyPanelState60 struct {
	recordingAction string
	draftInput      string
	errorAction     string
	conflictAction  string
	errorText       string
}

func defaultIslandHotkeyMap() map[string]string {
	out := make(map[string]string, len(islandHotkeyActions60))
	for _, spec := range islandHotkeyActions60 {
		out[spec.ID] = spec.DefaultHotkey
	}
	return out
}

func islandHotkeyActionTitle(id string) string {
	if id == "QuickReminderHotkey" {
		return "一句话提醒"
	}
	for _, spec := range islandHotkeyActions60 {
		if spec.ID == id {
			return spec.Title
		}
	}
	return id
}

func (a *App) islandHotkeyBindings() map[string]string {
	out := defaultIslandHotkeyMap()
	raw, ok := a.settings()["IslandHotkeys"].(map[string]any)
	if !ok {
		return out
	}
	for _, spec := range islandHotkeyActions60 {
		if v, exists := raw[spec.ID]; exists {
			if strVal, ok := v.(string); ok {
				out[spec.ID] = strings.TrimSpace(strVal)
			}
		}
	}
	return out
}

func normalizeHotkeyKeyToken(tok string) (string, bool) {
	u := strings.ToUpper(strings.TrimSpace(tok))
	if u == "" {
		return "", false
	}
	if len(u) == 1 && ((u[0] >= 'A' && u[0] <= 'Z') || (u[0] >= '0' && u[0] <= '9')) {
		return u, true
	}
	if strings.HasPrefix(u, "F") && len(u) >= 2 && len(u) <= 3 {
		n := 0
		valid := true
		for i := 1; i < len(u); i++ {
			if u[i] < '0' || u[i] > '9' {
				valid = false
				break
			}
			n = n*10 + int(u[i]-'0')
		}
		if valid && n >= 1 && n <= 24 {
			return fmt.Sprintf("F%d", n), true
		}
	}
	switch u {
	case "SPACE":
		return "Space", true
	case "TAB":
		return "Tab", true
	case "ENTER", "RETURN":
		return "Enter", true
	case "UP":
		return "Up", true
	case "DOWN":
		return "Down", true
	case "LEFT":
		return "Left", true
	case "RIGHT":
		return "Right", true
	case "HOME":
		return "Home", true
	case "END":
		return "End", true
	case "PAGEUP", "PGUP":
		return "PageUp", true
	case "PAGEDOWN", "PGDN":
		return "PageDown", true
	case "INSERT", "INS":
		return "Insert", true
	case "DELETE", "DEL":
		return "Delete", true
	}
	return "", false
}

// normalizeHotkeyString 将用户输入标准化为与 C++ hotkey_engine 一致的规范组合键（如 Ctrl+Alt+F7）。
// 空字符串表示清空禁用，合法返回 ("", "")。
func normalizeHotkeyString(raw string) (string, string) {
	trimmed := strings.TrimSpace(raw)
	if trimmed == "" {
		return "", ""
	}
	if len(trimmed) > 64 {
		return "", "快捷键长度过长，请重新录制"
	}
	parts := strings.Split(trimmed, "+")
	var hasCtrl, hasAlt, hasShift, hasWin bool
	var keyToken string
	for _, p := range parts {
		part := strings.TrimSpace(p)
		if part == "" {
			return "", "快捷键格式无效，例如 Ctrl+Alt+F7"
		}
		switch strings.ToUpper(part) {
		case "CTRL", "CONTROL":
			hasCtrl = true
		case "ALT", "OPTION":
			hasAlt = true
		case "SHIFT":
			hasShift = true
		case "WIN", "WINDOWS", "SUPER", "META", "CMD":
			hasWin = true
		default:
			if keyToken != "" {
				return "", "仅支持单个主键搭配修饰键，例如 Ctrl+Shift+V"
			}
			norm, ok := normalizeHotkeyKeyToken(part)
			if !ok {
				return "", fmt.Sprintf("不支持的按键“%s”，请使用字母、数字或 F1-F24", part)
			}
			keyToken = norm
		}
	}
	if keyToken == "" {
		return "", "请同时按下主键（如字母、数字或 F1-F12）"
	}
	if !hasCtrl && !hasAlt && !hasShift && !hasWin {
		return "", "全局快捷键至少需要包含 Ctrl、Alt、Shift 或 Win 修饰键"
	}
	var out []string
	if hasCtrl {
		out = append(out, "Ctrl")
	}
	if hasAlt {
		out = append(out, "Alt")
	}
	if hasShift {
		out = append(out, "Shift")
	}
	if hasWin {
		out = append(out, "Win")
	}
	out = append(out, keyToken)
	return strings.Join(out, "+"), ""
}

func uiKeyToHotkeyToken(key ui.Key) (string, bool) {
	if key >= ui.KeyA && key <= ui.KeyZ {
		return string(rune('A' + int(key-ui.KeyA))), true
	}
	if key >= ui.Key0 && key <= ui.Key9 {
		return string(rune('0' + int(key-ui.Key0))), true
	}
	if key >= ui.KeyF1 && key <= ui.KeyF12 {
		return fmt.Sprintf("F%d", int(key-ui.KeyF1)+1), true
	}
	switch key {
	case ui.KeySpace:
		return "Space", true
	case ui.KeyTab:
		return "Tab", true
	case ui.KeyEnter:
		return "Enter", true
	case ui.KeyUp:
		return "Up", true
	case ui.KeyDown:
		return "Down", true
	case ui.KeyLeft:
		return "Left", true
	case ui.KeyRight:
		return "Right", true
	case ui.KeyHome:
		return "Home", true
	case ui.KeyEnd:
		return "End", true
	case ui.KeyPageUp:
		return "PageUp", true
	case ui.KeyPageDown:
		return "PageDown", true
	case ui.KeyInsert:
		return "Insert", true
	case ui.KeyDelete:
		return "Delete", true
	default:
		return "", false
	}
}

// formatCapturedHotkey 将实时按下的修饰键与主键格式化为规范组合键字符串。
func formatCapturedHotkey(mods ui.Modifiers, key ui.Key) (canonical string, cancel bool, clear bool, errMsg string) {
	if mods == 0 && key == ui.KeyEscape {
		return "", true, false, ""
	}
	if mods == 0 && (key == ui.KeyBackspace || key == ui.KeyDelete) {
		return "", false, true, ""
	}
	tok, ok := uiKeyToHotkeyToken(key)
	if !ok {
		return "", false, false, "该按键暂不支持作为全局快捷键，请使用字母、数字或 F1-F12"
	}
	if mods == 0 {
		return "", false, false, "全局快捷键至少需要包含 Ctrl、Alt、Shift 或 Win 修饰键"
	}
	var parts []string
	if mods&ui.Ctrl != 0 {
		parts = append(parts, "Ctrl")
	}
	if mods&ui.Alt != 0 {
		parts = append(parts, "Alt")
	}
	if mods&ui.Shift != 0 {
		parts = append(parts, "Shift")
	}
	if mods&ui.Super != 0 {
		parts = append(parts, "Win")
	}
	parts = append(parts, tok)
	return strings.Join(parts, "+"), false, false, ""
}

// detectHotkeyConflict 检查 candidate 是否与其他 9 项动作或「一句话提醒」快捷键冲突。
func detectHotkeyConflict(bindings map[string]string, quickReminderHotkey, targetID, candidate string) (conflictID, conflictTitle string) {
	normCand, errMsg := normalizeHotkeyString(candidate)
	if errMsg != "" || normCand == "" {
		return "", ""
	}
	for _, spec := range islandHotkeyActions60 {
		if spec.ID == targetID {
			continue
		}
		existing, _ := normalizeHotkeyString(bindings[spec.ID])
		if existing != "" && strings.EqualFold(existing, normCand) {
			return spec.ID, spec.Title
		}
	}
	if normQuick, _ := normalizeHotkeyString(quickReminderHotkey); normQuick != "" && strings.EqualFold(normQuick, normCand) {
		return "QuickReminderHotkey", islandHotkeyActionTitle("QuickReminderHotkey")
	}
	return "", ""
}

func (a *App) saveIslandHotkeys(actionID string, bindings map[string]string) {
	// 在线只提交当前动作，避免连续录制时用旧快照覆盖刚保存的按键。
	if a.Connected {
		if actionID == "" {
			a.command("hotkeyReset", nil)
		} else {
			a.command("hotkeyUpdate", map[string]any{"action": actionID, "hotkey": bindings[actionID]})
		}
		return
	}
	payload := make(map[string]any, len(islandHotkeyActions60))
	for _, spec := range islandHotkeyActions60 {
		payload[spec.ID] = bindings[spec.ID]
	}
	a.pushNative("IslandHotkeys", payload)
}

func (a *App) applyIslandHotkey(actionID, rawHotkey string) bool {
	canonical, errMsg := normalizeHotkeyString(rawHotkey)
	if errMsg != "" {
		a.hotkeys60.errorAction = actionID
		a.hotkeys60.conflictAction = ""
		a.hotkeys60.errorText = errMsg
		return false
	}
	bindings := a.islandHotkeyBindings()
	quick := a.leafString("QuickReminderHotkey", "")
	if conflictID, conflictTitle := detectHotkeyConflict(bindings, quick, actionID, canonical); conflictID != "" {
		a.hotkeys60.errorAction = actionID
		a.hotkeys60.conflictAction = conflictID
		a.hotkeys60.errorText = fmt.Sprintf("快捷键 %s 与「%s」冲突，请更换其他组合键", canonical, conflictTitle)
		return false
	}
	bindings[actionID] = canonical
	a.hotkeys60.recordingAction = ""
	a.hotkeys60.draftInput = ""
	a.hotkeys60.errorAction = ""
	a.hotkeys60.conflictAction = ""
	a.hotkeys60.errorText = ""
	a.saveIslandHotkeys(actionID, bindings)
	return true
}

func (a *App) resetIslandHotkeysToDefault() {
	defaults := defaultIslandHotkeyMap()
	a.hotkeys60.recordingAction = ""
	a.hotkeys60.draftInput = ""
	a.hotkeys60.errorAction = ""
	a.hotkeys60.conflictAction = ""
	a.hotkeys60.errorText = ""
	a.saveIslandHotkeys("", defaults)
}

func (a *App) islandHotkeysSection60(t *tokens60, x, y, w float32) float32 {
	const gap = themes.CardGap60
	const pad = themes.CardPad60
	const headerH = float32(60)
	const rowH = float32(62)

	y = SectionHeader60(t, "全局快捷键", "", x, y, w)

	bindings := a.islandHotkeyBindings()
	canWrite := a.Connected || a.onCommand != nil || a.Data != ""

	// 计算冲突与状态提示条
	bannerMsg := a.hotkeys60.errorText
	if bannerMsg == "" {
		if report, ok := a.State["islandHotkeys"].(map[string]any); ok {
			if okFlag, has := report["allSucceeded"].(bool); has && !okFlag {
				if msg := stateString(report, "", "message"); msg != "" {
					bannerMsg = msg
				}
			}
		}
	}
	if bannerMsg != "" {
		y = StatusBanner60(t, themes.ToneCritical, "", bannerMsg, "", x, y, w, "", nil) + 10
	}

	cardH := headerH + float32(len(islandHotkeyActions60))*rowH
	card60(t, x, y, w, cardH, themes.RadiusCard60)

	// 顶部标题行与一键恢复默认
	label60(fmt.Sprintf("灵动岛与效率工作流全局快捷键（共 %d 项）", len(islandHotkeyActions60)), x+pad, y+12, 13.5, t.text, 600, max(120, w-2*pad-116)).Style(s.Overflow(s.Clip))
	label60("点击「录制」后直接按下组合键，按 Esc 取消、Backspace 清空，修改后实时同步至核心", x+pad, y+33, 11.5, t.secondary, 400, max(120, w-2*pad-116)).Style(s.Overflow(s.Clip))
	Button60(t, "hotkey-reset-defaults", x+w-pad-104, y+15, 104, 30, "恢复默认", "", ButtonKindSecondary, canWrite, func() {
		a.resetIslandHotkeysToDefault()
		a.requestRebuild()
	})
	rule60(t, x+pad, y+headerH-1, w-2*pad)

	rowY := y + headerH
	for i, spec := range islandHotkeyActions60 {
		spec := spec
		val := bindings[spec.ID]
		isRecording := a.hotkeys60.recordingAction == spec.ID
		isConflict := a.hotkeys60.errorAction == spec.ID || a.hotkeys60.conflictAction == spec.ID

		if isConflict {
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(x+6), s.Top(rowY+4), s.Width(w-12), s.Height(rowH-8),
				s.Radius(10), s.Background(AlphaCol(t.red, 0.08)), s.BorderWidth(1), s.BorderColor(AlphaCol(t.red, 0.35)),
			).IgnoreInput(true)
		}

		const clearW = float32(58)
		const recW = float32(72)
		const badgeW = float32(148)
		const ctrlGap = float32(8)
		rightCtrlTotal := badgeW + recW + clearW + ctrlGap*2
		titleW := max(float32(120), w-2*pad-rightCtrlTotal-12)

		titleColor := t.text
		detailText := spec.Detail
		detailColor := t.secondary
		if isConflict {
			titleColor = t.red
			detailColor = t.red
			if a.hotkeys60.errorAction == spec.ID && a.hotkeys60.errorText != "" {
				detailText = a.hotkeys60.errorText
			} else if a.hotkeys60.conflictAction == spec.ID {
				detailText = "与当前录制快捷键冲突，请调整其中一项"
			}
		}

		label60(spec.Title, x+pad, rowY+11, 13.5, titleColor, 600, titleW).Style(s.Overflow(s.Clip))
		label60(detailText, x+pad, rowY+33, 11.5, detailColor, 400, titleW).Style(s.Overflow(s.Clip))

		clearX := x + w - pad - clearW
		recX := clearX - ctrlGap - recW
		badgeX := recX - ctrlGap - badgeW
		ctrlY := rowY + (rowH-30)/2

		if isRecording {
			recSig := ui.NewSignal(a.hotkeys60.draftInput)
			ti := ui.TextInput(recSig).
				Placeholder("请按组合键…").
				OnChange(func() {
					a.hotkeys60.draftInput = recSig.Peek()
				}).
				OnSubmit(func() {
					a.applyIslandHotkey(spec.ID, a.hotkeys60.draftInput)
					a.requestRebuild()
				}).
				OnTextKey(func(k ui.TextKey) bool {
					canonical, cancel, clear, errMsg := formatCapturedHotkey(k.Mods, k.Key)
					if cancel {
						a.hotkeys60.recordingAction = ""
						a.hotkeys60.draftInput = ""
						a.hotkeys60.errorAction = ""
						a.hotkeys60.conflictAction = ""
						a.hotkeys60.errorText = ""
						a.requestRebuild()
						return true
					}
					if clear {
						a.applyIslandHotkey(spec.ID, "")
						a.requestRebuild()
						return true
					}
					if errMsg != "" {
						a.hotkeys60.errorAction = spec.ID
						a.hotkeys60.conflictAction = ""
						a.hotkeys60.errorText = errMsg
						a.requestRebuild()
						return true
					}
					a.hotkeys60.draftInput = canonical
					a.applyIslandHotkey(spec.ID, canonical)
					a.requestRebuild()
					return true
				}).
				AutoFocus().
				Label("录制快捷键 " + spec.Title)
			ti.Style(
				s.Position(s.Absolute), s.Left(badgeX), s.Top(ctrlY), s.Width(badgeW), s.Height(30),
				s.Radius(8), s.Font(UIFont), s.FontSize(12), s.TextColor(Col(t.text)),
				s.Background(Col(t.inset)), s.BorderWidth(1.5), s.BorderColor(Col(t.blue)),
				s.Padding(0, 8, 0, 8),
			)
		} else {
			disp := val
			dispColor := t.text
			bgCol := Col(t.inset)
			bdCol := AlphaCol(t.text, 0.12)
			if disp == "" {
				disp = "未设置"
				dispColor = t.muted
			}
			if isConflict {
				dispColor = t.red
				bdCol = AlphaCol(t.red, 0.6)
			}
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(badgeX), s.Top(ctrlY), s.Width(badgeW), s.Height(30),
				s.Radius(8), s.Background(bgCol), s.BorderWidth(1), s.BorderColor(bdCol),
			).IgnoreInput(true).Children(func() {
				label60(disp, 8, 6, 12, dispColor, 600, badgeW-16).Style(s.Overflow(s.Clip)).IgnoreInput(true)
			})
		}

		recLabel := "录制"
		recKind := ButtonKindSecondary
		if isRecording {
			recLabel = "取消"
			recKind = ButtonKindPrimary
		}
		Button60(t, "hotkey-rec-"+spec.ID, recX, ctrlY, recW, 30, recLabel, "", recKind, canWrite, func() {
			if a.hotkeys60.recordingAction == spec.ID {
				a.hotkeys60.recordingAction = ""
				a.hotkeys60.draftInput = ""
				a.hotkeys60.errorAction = ""
				a.hotkeys60.conflictAction = ""
				a.hotkeys60.errorText = ""
			} else {
				a.hotkeys60.recordingAction = spec.ID
				a.hotkeys60.draftInput = ""
				a.hotkeys60.errorAction = ""
				a.hotkeys60.conflictAction = ""
				a.hotkeys60.errorText = ""
			}
			a.requestRebuild()
		})

		Button60(t, "hotkey-clear-"+spec.ID, clearX, ctrlY, clearW, 30, "清空", "", ButtonKindSecondary, canWrite && val != "", func() {
			a.applyIslandHotkey(spec.ID, "")
			a.requestRebuild()
		})

		if i < len(islandHotkeyActions60)-1 {
			rule60(t, x+pad, rowY+rowH-1, w-2*pad)
		}
		rowY += rowH
	}
	return y + cardH + gap
}
