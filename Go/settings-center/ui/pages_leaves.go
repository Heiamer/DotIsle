// 控制中心设置叶子页与共享设置控件。
package ui

import (
	"fmt"
	"math"
	"os"
	"strconv"
	"strings"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// leafSettingsBody dispatches one leaf tab (views.rs fn settings + extra) and
// returns the content height for the scroll bounds.
func (a *App) leafSettingsBody(p *Palette, x, y, w float32, tab uint8) float32 {
	switch tab {
	case 0:
		return a.appearanceBody(p, x, y, w)
	case 1:
		return a.lyricBody(p, x, y, w)
	case 2:
		return a.notificationPrefsBody(p, x, y, w)
	case 3:
		return a.aboutBody(p, x, y, w)
	case 4:
		return a.windowBody(p, x, y, w)
	case 5:
		return a.devicesBody(p, x, y, w)
	case 6:
		return a.soundsBody(p, x, y, w)
	case 7:
		return a.appRulesBody(p, x, y, w)
	case 8:
		return a.focusPrefsBody(p, x, y, w)
	case 9:
		return a.moduleManagerBody(p, x, y, w)
	case tabHotkeys60:
		t := theme60(p)
		y = a.islandHotkeysSection60(&t, x, y, w) + themes.CardGap60
		hotkey := a.leafString("QuickReminderHotkey", "")
		if hotkey == "" {
			hotkey = "尚未设置"
		}
		return a.leafEditRow(p, x, y, w, "QuickReminderHotkey", "一句话提醒快捷键", hotkey, "修改快捷键", "例如 Ctrl+Alt+R · 留空关闭")
	case tabMessages60:
		return a.messagePrefsBody60(p, x, y, w)
	case tabFeedback60:
		return a.feedback60Body(p, x, y, w)
	}
	return y
}

// ---- shared row builders (preferences_ui.rs helpers) --------------------------------

type leafToggleRow struct {
	title, detail, key string
	def                bool
}

func leafHeading(p *Palette, title string, x, y, w float32) float32 {
	t := theme60(p)
	return couiCategory60(&t, title, x, y+4, w)
}

// leafToggles is the toggle panel: rows*76+12, each row 76 DIP with its switch.
func (a *App) leafToggles(p *Palette, x, y, w float32, rows []leafToggleRow) float32 {
	s := &p.Scheme
	settingCard(x, y, w, float32(len(rows))*settingToggleH, s.Container)
	for i, row := range rows {
		on := a.leafBool(row.key, row.def)
		top := y + float32(i)*settingToggleH
		if i != 0 {
			settingSeparator(p, x+16, top, w-32)
		}
		settingToggleRow(p, row.key, row.title, row.detail, x+16, top, w-32, on, func() {
			if row.key == wechatHintsKey {
				if !on {
					a.openWechatWarning()
					return
				}
				a.pushNative(row.key, false)
				a.command("imConfigure", map[string]any{"wechat": false})
				return
			}
			a.pushNative(row.key, !on)
		})
	}
	return y + float32(len(rows))*settingToggleH + 16
}

// leafAction is one settings row in its own card, with a trailing button.
func leafAction(p *Palette, x, y, w float32, title, detail, label string, onClick func()) float32 {
	t := theme60(p)
	const pad, buttonW, h = themes.CardPad60, float32(120), float32(62)
	card60(&t, x, y, w, h, 0)
	textW := w - 2*pad - buttonW - 12
	if detail == "" {
		label60(title, x+pad, y+(h-19)/2, themes.TypeBodyStrong60.Size, t.text, 500, textW)
	} else {
		label60(title, x+pad, y+11, themes.TypeBodyStrong60.Size, t.text, 500, textW)
		label60(detail, x+pad, y+33, 12, t.secondary, 400, textW).Tooltip(detail)
	}
	Button60(&t, title, x+w-pad-buttonW, y+(h-32)/2, buttonW, 32, label, "", ButtonKindSecondary, true, onClick).Label(title)
	return y + h + themes.CardGap60
}

// leafChoices is a card holding one segmented choice.
func leafChoices(p *Palette, x, y, w float32, title string, options [][2]string, current string, onPick func(value string)) float32 {
	t := theme60(p)
	card60(&t, x, y, w, generalChoiceH60(w, len(options)), 0)
	return generalChoice60(&t, x, y, w, title, options, current, false, onPick) + themes.CardGap60
}

// rangeRow60 is a card with title, slider and live value on one line. slider
// draws the control into the box it is given.
func rangeRow60(t *tokens60, x, y, w float32, title, value string, slider func(x, y, w float32)) float32 {
	const h = themes.RowHeight56
	card60(t, x, y, w, h, 0)
	rangeLine60(t, x, y, w, title, value, slider)
	return y + h + themes.CardGap60
}

func rangeLine60(t *tokens60, x, y, w float32, title, value string, slider func(x, y, w float32)) {
	const pad, h, valueW = themes.CardPad60, themes.RowHeight56, float32(64)
	trackW := min(float32(320), w-2*pad-valueW-150)
	label60(title, x+pad, y+(h-19)/2, themes.TypeBodyStrong60.Size, t.text, 500, w-2*pad-valueW-trackW-12).Tooltip(title)
	slider(x+w-pad-valueW-trackW, y+(h-28)/2, trackW)
	rightLabel60(value, x+w-pad-valueW, y+(h-18)/2, valueW, 13, t.secondary, false)
}

func (a *App) leafRange(p *Palette, x, y, w float32, title, key string, def, min, max float64, unit string, onCommit func(float64)) float32 {
	t := theme60(p)
	committed := a.leafFloat(key, def)
	value := min + (max-min)*leafSliderFrac(key, committed, min, max)
	return rangeRow60(&t, x, y, w, title, fmt.Sprintf("%.0f %s", value, unit), func(x, y, w float32) {
		leafSettingsSlider(p, title, key, x, y, w, min, max, committed, onCommit)
	})
}

// ---- settings slider (settings_slider.rs) --------------------------------------------

// The kit Slider tracks a 0..1 knob at its own geometry; the Rust settings pages
// draw the MIUIX pill slider (28px track, radius 14, thumb 28*0.36) with a
// commit-on-release contract: preview while dragging, one native edit on release.
type leafSliderState struct {
	frac       float64
	fracSig    *ui.Signal[float64]
	pressedSig *ui.Signal[bool]
	prev       float64
	hadPrev    bool
	commit     float64
	sawCommit  bool
	held       bool // the pointer was down in some build since the last release
}

var leafSliders = map[string]*leafSliderState{}

func leafSliderStateFor(key string, committed, min, max float64) *leafSliderState {
	st, ok := leafSliders[key]
	if !ok {
		f := leafFraction(committed, min, max)
		st = &leafSliderState{
			frac:       f,
			fracSig:    ui.NewSignal(f),
			pressedSig: ui.NewSignal(false),
			commit:     committed,
		}
		leafSliders[key] = st
	}
	if st.fracSig == nil {
		st.fracSig = ui.NewSignal(st.frac)
	}
	if st.pressedSig == nil {
		st.pressedSig = ui.NewSignal(st.held)
	}
	return st
}

// leafSliderFrac is the live display fraction of one slider key.
func leafSliderFrac(key string, def, min, max float64) float64 {
	if st, ok := leafSliders[key]; ok {
		return st.frac
	}
	return leafFraction(def, min, max)
}

func leafFraction(v, min, max float64) float64 {
	if max <= min {
		return 0
	}
	f := (v - min) / (max - min)
	if f < 0 {
		return 0
	}
	if f > 1 {
		return 1
	}
	return f
}

// leafSettingsSlider 子页滑块：通过持久化 Signal 实时跟手拖动，松手时一次性提交原生配置。
func leafSettingsSlider(p *Palette, label, key string, x, y, w float32, min, max, committed float64, onCommit func(float64)) {
	st := leafSliderStateFor(key, committed, min, max)
	if !st.held && (!st.sawCommit || st.commit != committed) {
		st.commit = committed
		st.sawCommit = true
		if !st.hadPrev || st.frac == st.prev {
			st.frac = leafFraction(committed, min, max)
			st.fracSig.Set(st.frac)
		}
	}
	knob := ui.SliderBase(st.fracSig, 0, 1).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(28)).
		Label(label).FocusRing(false)
	knob.Children(func() { sliderVisual(p, w, 28, st.fracSig, st.pressedSig, true) })
	commitFrac := func(f float64, rewind bool) {
		v := math.Round(min + (max-min)*f)
		if v < min {
			v = min
		}
		if v > max {
			v = max
		}
		if v != st.commit {
			onCommit(v)
			st.commit = v
			st.sawCommit = true
		}
		if rewind {
			st.frac = leafFraction(v, min, max)
			st.fracSig.Set(st.frac)
		}
	}
	knob.OnPointer(func(ev ui.PointerEvent) {
		switch ev.Kind {
		case ui.PointerPress:
			if ev.Button == 0 {
				st.held = true
				st.pressedSig.Set(true)
				st.commit = committed
				st.sawCommit = true
			}
		case ui.PointerRelease, ui.PointerCancel:
			if st.held {
				st.held = false
				st.pressedSig.Set(false)
				v := clamp01(st.fracSig.Peek())
				st.frac = v
				if onCommit != nil {
					commitFrac(v, true)
				}
			}
		}
	})
	ui.Effect(func() {
		v := clamp01(st.fracSig.Get())
		if v != st.frac {
			st.frac = v
			if !st.held && knob.Focused() && onCommit != nil {
				commitFrac(v, false)
			}
		}
	})
	st.prev = st.frac
	st.hadPrev = true
}

// ---- inline edit rows (Action::EditSetting dialogs become inline fields) -------------

type leafEditField struct {
	text       string
	lastNative string
	seeded     bool
	focused    bool
}

var (
	leafEditFields = map[string]*leafEditField{}
	leafEditOpen   = map[string]bool{}
)

func leafIsListKey(key string) bool {
	switch key {
	case "IgnoredSources", "NotificationAllowedApps", "NotificationBlockedApps":
		return true
	}
	return false
}

// leafEditNativeText renders the native setting as editable text: arrays join with
// "; " exactly like Action::EditSetting.
func (a *App) leafEditNativeText(key string) string {
	raw, ok := a.settings()[key]
	if !ok {
		return ""
	}
	if leafIsListKey(key) {
		if arr, ok := raw.([]any); ok {
			parts := make([]string, 0, len(arr))
			for _, item := range arr {
				if s, ok := item.(string); ok {
					parts = append(parts, s)
				}
			}
			return strings.Join(parts, "; ")
		}
		return ""
	}
	s, _ := raw.(string)
	return s
}

// leafCommitEdit submits the dialog: list keys split on ';' / '；', trim and drop
// empties (SaveModal DialogKind::Setting); everything else sends the raw string.
func (a *App) leafCommitEdit(key, text string) {
	st := leafEditFields[key]
	if leafIsListKey(key) {
		parts := strings.FieldsFunc(text, func(r rune) bool { return r == ';' || r == '；' })
		list := make([]string, 0, len(parts))
		for _, part := range parts {
			part = strings.TrimSpace(part)
			if part != "" {
				list = append(list, part)
			}
		}
		a.pushNative(key, list)
		if st != nil {
			st.lastNative = strings.Join(list, "; ")
		}
		return
	}
	a.pushNative(key, text)
	if st != nil {
		st.lastNative = text
	}
}

// leafEditRow is the Action::EditSetting row; the button unfolds an inline field
// (the Rust dialog equivalent) and Enter or 保存 commits the native edit.
func (a *App) leafEditRow(p *Palette, x, y, w float32, key, title, detail, button, hint string) float32 {
	s := &p.Scheme
	y = leafAction(p, x, y, w, title, detail, button, func() {
		leafEditOpen[key] = !leafEditOpen[key]
	})
	if !leafEditOpen[key] {
		return y
	}
	st, ok := leafEditFields[key]
	if !ok {
		st = &leafEditField{}
		leafEditFields[key] = st
	}
	native := a.leafEditNativeText(key)
	if !st.seeded || (!st.focused && native != st.lastNative) {
		st.text = native
		st.lastNative = native
		st.seeded = true
	}
	settingCard(x, y, w, 96, s.Container)
	textSig := ui.NewSignal(st.text)
	ui.Effect(func() { st.text = textSig.Get() })
	ti := ui.TextInput(textSig).Placeholder(hint).OnSubmit(func() {
		a.leafCommitEdit(key, st.text)
		leafEditOpen[key] = false
		a.requestRebuild()
	})
	input := ti.Style(style.Position(style.Absolute), style.Left(x+24), style.Top(y+16), style.Width(w-184), style.Height(48), style.FontSize(14), style.TextColor(Col(s.OnSurface)))
	fieldStyle(&input, p)
	st.focused = input.Focused()
	Button(p, "保存"+key, x+w-152, y+18, 128, 44, "保存", "check", true, true, func() {
		a.leafCommitEdit(key, st.text)
		leafEditOpen[key] = false
	})
	return y + 112
}

// ---- snapshot readers ----------------------------------------------------------------

func (a *App) leafBool(key string, def bool) bool {
	if v, ok := a.settings()[key].(bool); ok {
		return v
	}
	return def
}

func (a *App) leafString(key, def string) string {
	if v, ok := a.settings()[key].(string); ok {
		return v
	}
	return def
}

func (a *App) leafFloat(key string, def float64) float64 {
	if v, ok := a.settings()[key].(float64); ok {
		return v
	}
	return def
}

func leafStr(v any, def string) string {
	if s, ok := v.(string); ok {
		return s
	}
	return def
}

// ---- tab 1 · 歌词与本地文件 (views.rs group + extra tab 1) -----------------------------

func (a *App) lyricBody(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	y = leafHeading(p, "聆听偏好", x, y, w)
	rows := [][2]string{
		{"显示翻译", "Translation"},
		{"在线歌曲补全", "OnlineSongInfo"},
	}
	details := [2]string{
		"有译文时在当前歌词下方显示",
		"使用现有音乐服务补全歌曲信息和歌词",
	}
	stored := [2]*bool{&a.Prefs.Translation, &a.Prefs.Online}
	count := len(rows)

	settingCard(x, y, w, float32(count)*settingToggleH, s.Container)
	line := 0
	for i, row := range rows {
		key := row[1]
		on := a.leafBool(key, *stored[i])
		top := y + float32(line)*settingToggleH
		if line > 0 {
			settingSeparator(p, x+16, top, w-32)
		}
		line++
		settingToggleRow(p, key, row[0], details[i], x+16, top, w-32, on, func() {
			before := a.Prefs
			*stored[i] = !on
			if !a.savePrefs() {
				a.Prefs = before
				return
			}
			a.pushNative(key, !on)
		})
	}
	y += float32(count)*settingToggleH + themes.CardGap60

	y = a.leafToggles(p, x, y, w, []leafToggleRow{
		{"收起时显示翻译", "在胶囊的原文下方显示译文。", "CompactTranslation", true},
		{"中文双行", "没有翻译时显示下一句。", "ChineseTwoLine", true},
		{"显示译按钮", "在展开卡片的歌词旁显示语言切换按钮。", "TranslationButton", true},
	})

	// 本地歌词 folder panel.
	folders := a.localLyricFolders()
	settingCard(x, y, w, 62, s.Container)
	Label("本地歌词", x+themes.CardPad60, y+11, 14, s.OnSurface, false, w-180)
	Label(fmt.Sprintf("%d 个文件夹，匹配时优先使用", len(folders)), x+themes.CardPad60, y+33, 12, s.OnSurfaceVariant, false, w-180)
	Button(p, "管理歌词文件夹", x+w-themes.CardPad60-120, y+15, 120, 32, "添加文件夹", "", true, a.Connected && !a.localFoldersPending, func() {
		a.pickLocalFolder()
	})
	y += 62 + themes.CardGap60
	// Folder list with working per-folder removal (NativeEdit LocalFolders array).
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if len(folders) > 0 {
		h := float32(len(folders))*56 + 16
		settingCard(x, y, w, h, s.Container)
		for i, folder := range folders {
			rowY := y + 8 + float32(i)*56
			// TODO(mygo 1.0): .Top(rowY) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(s.Container)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			inner := ui.Box().Style(style.Position(style.Absolute), style.Left(x+8), style.Top(rowY), style.Width(w-16), style.Height(52), style.Radius(16), style.Background(Col(s.Container)))
			inner.Children(func() {
				Label(folder, 16, 15, 13, s.OnSurface, false, w-150)
			})
			index := i
			IconButton(p, "移除歌词文件夹", x+w-64, rowY+6, 44, 44, "close", false, a.Connected && !a.localFoldersPending, func() {
				remaining := make([]string, 0, len(folders)-1)
				remaining = append(remaining, folders[:index]...)
				remaining = append(remaining, folders[index+1:]...)
				a.setLocalLyricFolders(remaining)
			})
		}
		y += h + 16
	}

	return y

}

// ---- tab 2 · 应用通知与历史 (preferences_ui.rs extra tab 2) -----------------------------

func (a *App) notificationPrefsBody(p *Palette, x, y, w float32) float32 {

	t := theme60(p)
	const pad = themes.CardPad60
	inner := w - 2*pad

	// 卡片 1：核心通知接收（4 项紧凑合一卡）
	coreRows := []leafToggleRow{
		{"验证码灵动岛", "识别通知中的验证码，点击即可复制。", "VerificationCodeEnabled", true},
		{"接收应用通知", "在灵动岛显示 Windows 系统通知。", "NotificationsEnabled", true},
		{"暂停通知", "暂时暂停应用通知与到期提醒。", "PauseNotifications", false},
		{"点击通知打开应用", "点击通知正文时跳转到来源应用。", "NotificationClickOpenApp", true},
	}
	card1H := float32(len(coreRows)) * themes.RowHeight56
	card60(&t, x, y, w, card1H, themes.RadiusCard60)
	cur := y
	for i, row := range coreRows {
		row := row
		on := a.leafBool(row.key, row.def)
		cur = SettingRow60(&t, x+pad, cur, inner, row.title, row.detail, i < len(coreRows)-1, func(rx, ry, rh float32) {
			toggle60(&t, rx-36, ry+(rh-24)/2, on, func() { a.pushNative(row.key, !on) }).Label(row.key)
		})
	}
	y += card1H + themes.CardGap60

	// 卡片 2：通知历史与容量（3 项合一卡）
	histOn := a.leafBool("NotificationHistoryEnabled", true)
	limits := [][2]string{{"40 条", "40"}, {"80 条", "80"}, {"120 条", "120"}, {"200 条", "200"}}
	choiceH := generalChoiceH60(w, len(limits))
	card2H := themes.RowHeight56 + choiceH
	if histOn {
		card2H += themes.RowHeight56
	}
	card60(&t, x, y, w, card2H, themes.RadiusCard60)
	cur = SettingRow60(&t, x+pad, y, inner, "保留通知历史", "仅保留点屿实际接收的通知记录。", true, func(rx, ry, rh float32) {
		toggle60(&t, rx-36, ry+(rh-24)/2, histOn, func() { a.pushNative("NotificationHistoryEnabled", !histOn) }).Label("NotificationHistoryEnabled")
	})
	if histOn {
		committed := a.leafFloat("NotificationHistoryDays", 7)
		days := 1 + 29*leafSliderFrac("NotificationHistoryDays", committed, 1, 30)
		rangeLine60(&t, x, cur, w, "历史保留时间", fmt.Sprintf("%.0f 天", days), func(sx, sy, sw float32) {
			leafSettingsSlider(p, "历史保留时间", "NotificationHistoryDays", sx, sy, sw, 1, 30, committed, func(v float64) {
				a.pushNative("NotificationHistoryDays", int(v))
			})
		})
		cur += themes.RowHeight56
		rule60(&t, x+pad, cur, inner)
	}
	generalChoice60(&t, x, cur, w, "收件箱保留", limits, strconv.Itoa(int(a.leafFloat("NotificationInboxMaxItems", 80))), false, func(value string) {
		n, _ := strconv.Atoi(value)
		a.pushNative("NotificationInboxMaxItems", n)
	})
	y += card2H + themes.CardGap60

	// 折叠抽屉：应用筛选、黑白名单与通知预览（默认收起，外置编辑打开时自动展开）
	filterOpen := a.notifFilterOpen60 || leafEditOpen["NotificationAllowedApps"] || leafEditOpen["NotificationBlockedApps"]
	card60(&t, x, y, w, themes.RowHeight56, themes.RadiusCard60)
	y = generalAction60(&t, x, y, w, "应用筛选与通知预览", "允许列表、屏蔽列表与本地横幅效果预览。", boolText(filterOpen, "收起筛选", "展开筛选"), ButtonKindSecondary, true, func() {
		a.notifFilterOpen60 = !filterOpen
		if !a.notifFilterOpen60 {
			leafEditOpen["NotificationAllowedApps"] = false
			leafEditOpen["NotificationBlockedApps"] = false
		}
		a.requestRebuild()
	}) + themes.CardGap60
	if filterOpen {
		y = a.leafToggles(p, x, y, w, []leafToggleRow{
			{"只接收允许列表", "开启后仅接收列表中的应用。", "NotificationWhitelistEnabled", false},
			{"屏蔽指定应用", "开启后忽略屏蔽列表中的应用。", "NotificationBlacklistEnabled", false},
		})
		y = a.leafEditRow(p, x, y, w, "NotificationAllowedApps",
			"通知允许列表", "应用标识用分号分隔。", "编辑列表", "通知允许列表 · 分号分隔")
		y = a.leafEditRow(p, x, y, w, "NotificationBlockedApps",
			"通知屏蔽列表", "应用标识用分号分隔。", "编辑列表", "通知屏蔽列表 · 分号分隔")
		y = leafAction(p, x, y, w, "通知预览", "用本地示例检查横幅外观。", "预览通知", func() {
			a.command("notificationPreview", nil)
		})
	}
	return y

}

// ---- tab 13 · 消息聚合 ----------------------------------------------------------------

func (a *App) messagePrefsBody60(p *Palette, x, y, w float32) float32 {
	y = leafHeading(p, "消息灵动岛", x, y, w)
	t60 := theme60(p)
	y += a.imAggregatorCard60(&t60, x, y, w) + 16
	y = a.leafToggles(p, x, y, w, []leafToggleRow{
		{"微信", "默认关闭；存在账号风控风险，开启前需阅读并确认风控警告。", wechatHintsKey, false},
		{"飞书", "需在飞书中开启 Windows 系统通知。", "FeishuMessageHintsEnabled", true},
		{"钉钉", "需在钉钉中开启 Windows 系统通知。", "DingTalkMessageHintsEnabled", true},
		{"企业微信", "仅提醒有新消息，不读取聊天内容。", "WeComMessageHintsEnabled", true},
	})
	if status := stateString(a.State, "", "notificationState", "desktopToast", "message"); status != "" {
		Label(status, x+8, y, 12, p.Scheme.OnSurfaceVariant, false, w-16)
		y += 25
	}
	return y
}

// ---- tab 3 · 关于与更新 (software_update.rs render) ------------------------------------

func leafUpdateAction(phase string) (string, string) {
	switch phase {
	case "available":
		return "查看更新", "updateReview"
	case "ready":
		return "重启并安装", "updateApply"
	case "downloading", "switching", "verifying":
		return "取消下载", "updateCancel"
	case "skipped":
		return "恢复此次更新", "updateUnskip"
	case "checking", "applying", "restarting":
		return "", ""
	}
	return "检查更新", "checkUpdate"
}

func leafUpdateStatus(phase string) string {
	switch phase {
	case "checking":
		return "正在检查更新…"
	case "available":
		return "发现新版本"
	case "downloading":
		return "正在下载更新"
	case "switching":
		return "正在切换更新源"
	case "verifying":
		return "正在校验更新包"
	case "ready":
		return "更新已就绪"
	case "applying":
		return "正在安装更新"
	case "restarting":
		return "正在重启点屿"
	case "completed":
		return "更新已完成"
	case "failed":
		return "更新未完成"
	case "cancelled":
		return "已取消更新"
	case "skipped":
		return "已跳过此次更新"
	}
	return "检查软件更新"
}

// ---- tab 4 · 启动、窗口与字体 (preferences_ui.rs extra tab 4) ---------------------------

func (a *App) windowBody(p *Palette, x, y, w float32) float32 {
	return a.generalWindow60(p, x, y, w)
}

// ---- tab 5 · 设备连接提醒 (preferences_ui.rs extra tab 5) -------------------------------

func (a *App) devicesBody(p *Palette, x, y, w float32) float32 {

	t := theme60(p)
	const pad, rowH = themes.CardPad60, themes.RowHeight56
	inner := w - 2*pad
	masterOn := a.leafBool("DeviceRemindersEnabled", true)
	disconnOn := a.leafBool("DeviceDisconnectRemindersEnabled", true)
	devKinds := []leafToggleRow{
		{"耳机", "有线与蓝牙耳机", "HeadphoneConnectionRemindersEnabled", true},
		{"音响", "音响或扬声器", "SpeakerConnectionRemindersEnabled", true},
		{"手柄", "XInput 与 HID 手柄", "GamepadConnectionRemindersEnabled", true},
		{"鼠标", "休眠唤醒可能重复连接", "MouseConnectionRemindersEnabled", false},
		{"键盘", "休眠唤醒可能重复连接", "KeyboardConnectionRemindersEnabled", false},
	}
	rows := 1
	if masterOn {
		rows = 3
	}
	cardH := float32(rows)*rowH + 46
	card60(&t, x, y, w, cardH, themes.RadiusCard60)
	cur := cardHead60(&t, "bluetooth", "设备连接提醒", x, y, w)
	Button60(&t, "设备提醒预览", x+w-pad-88, y+8, 88, 30, "预览设备", "", ButtonKindSecondary, true, func() {
		a.command("devicePreview", map[string]any{"kind": "headphones", "connected": true})
	}).Label("设备提醒预览")
	cur = SettingRow60(&t, x+pad, cur, inner, "设备连接提醒", "识别外设接入与移除并在灵动岛弹出提示。", masterOn, func(rx, ry, rh float32) {
		toggle60(&t, rx-36, ry+(rh-24)/2, masterOn, func() { a.pushNative("DeviceRemindersEnabled", !masterOn) }).Label("DeviceRemindersEnabled")
	})
	if masterOn {
		var active []string
		for _, dk := range devKinds {
			if a.leafBool(dk.key, dk.def) {
				active = append(active, dk.title)
			}
		}
		summary := "未选择设备"
		if len(active) > 0 {
			summary = strings.Join(active, " · ")
		}
		const pickerW float32 = 200
		label60("提醒设备类型", x+pad, cur+8, 14, t.text, 500, inner-pickerW-16)
		label60("点击下拉勾选需要提醒连接的外设", x+pad, cur+30, 12, t.secondary, 400, inner-pickerW-16)
		a.popoverMenu60("devices-kind-picker", summary, "提醒设备类型", func(menu *ui.Menu) {
			for _, dk := range devKinds {
				dk := dk
				on := a.leafBool(dk.key, dk.def)
				menu.Item(dk.title + "（" + dk.detail + "）").Checked(on).OnClick(func() {
					a.pushNative(dk.key, !on)
				})
			}
		}).Style(
			style.Position(style.Absolute), style.Left(x+w-pad-pickerW), style.Top(cur+13),
			style.Width(pickerW), style.Height(30),
		)
		cur += rowH
		rule60(&t, x+pad, cur, inner)
		SettingRow60(&t, x+pad, cur, inner, "设备断开提醒", "移除设备时也显示提醒。", false, func(rx, ry, rh float32) {
			toggle60(&t, rx-36, ry+(rh-24)/2, disconnOn, func() { a.pushNative("DeviceDisconnectRemindersEnabled", !disconnOn) }).Label("DeviceDisconnectRemindersEnabled")
		})
	}
	return y + cardH + themes.CardGap60

}

// ---- tab 6 · 提醒音效 (preferences_ui.rs extra tab 6 + sound_section) ------------------

// The 12 original cues (dotisle_domain::sound_catalog::CUES): id, name, detail.
var leafSoundCues = [12][3]string{
	{"Soft", "柔点", "轻柔圆润 · 推荐通知"},
	{"Glass", "澄光", "通透轻亮 · 不尖锐"},
	{"Bell", "轻铃", "温暖和声 · 推荐待办"},
	{"Connect", "相遇", "轻快上行 · 推荐设备"},
	{"Bubble", "气泡", "圆润弹起 · 灵巧反馈"},
	{"Bloom", "花开", "三音绽放 · 轻盈舒展"},
	{"Ripple", "涟漪", "细小回响 · 安静提醒"},
	{"Breeze", "微风", "缓入轻落 · 柔和低频"},
	{"Wood", "木语", "短促木质 · 克制清晰"},
	{"Rise", "上扬", "三阶轻跃 · 积极反馈"},
	{"Drop", "落点", "两音收束 · 自然落下"},
	{"Finish", "和鸣", "完整和弦 · 完成提醒"},
}

// leafDefaultCue is sound_catalog::default_for.
func leafDefaultCue(prefix string) string {
	switch prefix {
	case "Todo":
		return "Bell"
	case "Device":
		return "Connect"
	case "Timer":
		return "Finish"
	}
	return "Soft"
}

// soundOpen keeps the accordion state (m.details); Rust defaults to all closed.
var leafSoundOpen = [4]bool{}

func (a *App) soundsBody(p *Palette, x, y, w float32) float32 {
	sections := [4]struct {
		index   int
		title   string
		prefix  string
		enabled string
		kind    string
		volume  string
		path    string
		level   float64
	}{
		{0, "应用通知", "Notification", "NotificationSoundEnabled", "NotificationSound",
			"NotificationVolume", "NotificationSoundPath", 35},
		{1, "待办提醒", "Todo", "TodoSoundEnabled", "TodoSound",
			"TodoVolume", "TodoSoundPath", 45},
		{2, "设备连接", "Device", "DeviceSoundEnabled", "DeviceSound",
			"DeviceVolume", "DeviceSoundPath", 55},
		{3, "计时器", "Timer", "TimerSoundEnabled", "TimerSound",
			"TimerVolume", "TimerSoundPath", 55},
	}

	t := theme60(p)
	const pad, rowH = themes.CardPad60, themes.RowHeight56
	inner := w - 2*pad
	// 统一单卡 4 行：每行直接提供 12 款原创音色下拉 + 试听 + 音量调节开关，告别 700px 巨型单选表
	cardH := 46 + float32(len(sections))*rowH
	card60(&t, x, y, w, cardH, themes.RadiusCard60)
	cur := cardHead60(&t, "volume_up", "提示音色（12 款原创短音）", x, y, w)
	Button60(&t, "恢复推荐音色", x+w-pad-104, y+8, 104, 30, "恢复推荐音色", "", ButtonKindSecondary, true, func() {
		a.command("resetBuiltinSounds", nil)
	}).Label("恢复推荐音色")
	for i, sec := range sections {
		sec := sec
		if i > 0 {
			rule60(&t, x+pad, cur, inner)
		}
		en := a.leafBool(sec.enabled, true)
		current := a.leafString(sec.kind, leafDefaultCue(sec.prefix))
		customPath := a.leafString(sec.path, "")
		custom := customPath != "" && a.leafString(sec.prefix+"SoundSource", "") != "Builtin"
		cueName := leafSoundCues[0][1]
		for _, cue := range leafSoundCues {
			if cue[0] == current {
				cueName = cue[1]
				break
			}
		}
		if custom {
			cueName = "自定义 WAV"
		}
		volNow := int(math.Round(a.leafFloat(sec.volume, sec.level)))
		sub := fmt.Sprintf("%s · 音量 %d%%", cueName, volNow)
		if !en {
			sub = "已关闭"
		}
		previewCmd := "soundPreview"
		if sec.prefix == "Device" {
			previewCmd = "deviceSoundPreview"
		}
		previewVal := func(kindID string) map[string]any {
			v := map[string]any{"category": sec.prefix, "todo": sec.prefix == "Todo"}
			if kindID != "" {
				v["kind"] = kindID
			}
			return v
		}

		// 右侧控件（从右到左）：开关(36) | 细节(52) | 试听(52) | 音色下拉(118)
		rx := x + w - pad
		toggle60(&t, rx-36, cur+(rowH-24)/2, en, func() {
			a.pushNative(sec.enabled, !en)
		}).Label(sec.enabled)
		rx -= 44
		Button60(&t, "sound-detail-"+sec.prefix, rx-52, cur+(rowH-30)/2, 52, 30, boolText(leafSoundOpen[sec.index], "收起", "音量"), "", ButtonKindText, true, func() {
			leafSoundOpen[sec.index] = !leafSoundOpen[sec.index]
			a.requestRebuild()
		}).Label("切换" + sec.title)
		rx -= 58
		Button60(&t, "试听"+sec.title, rx-52, cur+(rowH-30)/2, 52, 30, "试听", "", ButtonKindSecondary, true, func() {
			a.command(previewCmd, previewVal(""))
		}).Label("试听" + sec.title)
		rx -= 60
		const pickerW float32 = 116
		a.popoverMenu60("sound-cue-"+sec.prefix, cueName, sec.title+"音色", func(menu *ui.Menu) {
			for _, cue := range leafSoundCues {
				cue := cue
				menu.Item(cue[1] + " · " + cue[2]).Checked(!custom && current == cue[0]).OnClick(func() {
					a.command("soundSelect", map[string]any{"category": sec.prefix, "source": "Builtin", "kind": cue[0]})
				})
			}
			if customPath != "" {
				menu.Separator()
				menu.Item("使用自定义 WAV").Checked(custom).OnClick(func() {
					a.command("soundSelect", map[string]any{"category": sec.prefix, "source": "Custom"})
				})
			}
		}).Style(
			style.Position(style.Absolute), style.Left(rx-pickerW), style.Top(cur+(rowH-30)/2),
			style.Width(pickerW), style.Height(30),
		)
		textW := max(80, (rx-pickerW)-(x+pad)-12)
		label60(sec.title, x+pad, cur+8, 14, t.text, 500, textW)
		label60(sub, x+pad, cur+30, 12, t.secondary, 400, textW)
		cur += rowH
	}
	y += cardH + themes.CardGap60

	// 展开任意一项「音量」时，在下方紧凑展示该项的音量滑块与自定义 WAV 路径
	for _, sec := range sections {
		if !leafSoundOpen[sec.index] {
			continue
		}
		sec := sec
		y = a.leafRange(p, x, y, w, sec.title+"音量", sec.volume, sec.level, 0, 100, "%", func(v float64) {
			a.pushNative(sec.volume, int(v))
		})
		customPath := a.leafString(sec.path, "")
		wavDetail := customPath
		if wavDetail == "" {
			wavDetail = "本地 PCM WAV · 可选"
		}
		y = a.leafEditRow(p, x, y, w, sec.path, sec.title+"自定义 WAV", wavDetail, "设置文件", "PCM WAV 完整路径 · 留空使用内置音色")
	}
	return y

}

// ---- tab 7 · 按应用提醒 (preferences_ui.rs extra tab 7) ---------------------------------

func (a *App) appRulesBody(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	y = a.leafToggles(p, x, y, w, []leafToggleRow{
		{"进入应用时提醒", "进入指定应用时显示预设提醒。", "AppEntryRemindersEnabled", false},
		{"前台使用时长提醒", "按每天累计前台使用时间提醒。", "AppUsageRemindersEnabled", false},
	})
	// TODO: Action::EditRule(None) opens the 新建应用提醒 dialog (name, path, message,
	// cooldown and threshold fields, trigger chip, appRuleSave); the dialog flow
	// lands before this button can work.
	Button(p, "新建应用提醒", x, y, 176, 44, "新建应用提醒", "add", false, true, func() {
		a.ruleEditID = ""
		a.showRuleDialog = true
	})
	y += 64
	rules, _ := a.State["appRules"].([]any)
	for _, item := range rules {
		rule, _ := item.(map[string]any)
		if rule == nil {
			continue
		}
		id := leafStr(rule["id"], "")
		enabled := rule["enabled"] == true
		settingCard(x, y, w, 164, s.Container)
		Label(leafStr(rule["name"], "应用提醒"), x+24, y+14, 18, s.OnSurface, true, w-260)
		Label(leafStr(rule["message"], ""), x+24, y+46, 13, s.OnSurfaceVariant, false, w-48)
		Label(leafStr(rule["executablePath"], ""), x+24, y+74, 11, s.OnSurfaceVariant, false, w-48)
		// Action::EditRule(Some(id)): the rule dialog pre-fills from this row.
		Button(p, "编辑规则"+id, x+24, y+110, 100, 36, "编辑", "", true, true, func() {
			a.ruleEditID = id
			a.showRuleDialog = true
		})
		action, label := "enable", "启用"
		if enabled {
			action, label = "disable", "停用"
		}
		revision := rule["revision"]
		Button(p, label+"规则"+id, x+136, y+110, 120, 36, label, "", true, true, func() {
			a.command("appRuleAction", map[string]any{"id": id, "action": action, "revision": revision})
		})
		y += 180
	}
	return y
}

// ---- tab 8 · 计时与待办偏好 (preferences_ui.rs extra tab 8) ------------------------------

func (a *App) focusPrefsBody(p *Palette, x, y, w float32) float32 {
	y = leafHeading(p, "待办与专注", x, y, w)
	y = a.leafToggles(p, x, y, w, []leafToggleRow{
		{"待办到期提醒", "到期后显示提醒。", "TodoRemindersEnabled", true},
		{"待办灵动岛组件", "有未完成待办时可切换到清单。", "TodoIslandEnabled", true},
		{"专注正向计时", "为新建专注计时使用正向显示。", "FocusCountUp", false},
		{"锁屏暂停专注", "解锁后可逐项继续计时。", "FocusPauseOnLock", false},
	})
	return a.islandColorRow(p, x, y, w, "新待办默认颜色", "TodoDefaultColor", "#F3D79B")
}

// ---- tab 9 · 模块管理 (module_management.rs render) --------------------------------------

// The 15 internal modules (dotisle_module_api::MODULES): id, label.
var leafModules = [15][2]string{
	{"core", "CORE 核心"}, {"desktop", "桌面组件渲染"}, {"focus", "计时与流程"},
	{"todos", "待办与快捷提醒"}, {"music", "音乐与播放器"}, {"lyrics", "歌词检索与同步"},
	{"notifications", "通知接收"}, {"history", "通知历史"}, {"automation", "应用提醒规则"},
	{"devices", "设备连接提醒"}, {"osd", "系统状态提示"}, {"sound", "音效"},
	{"widgets", "桌面组件"}, {"themes", "主题与配色"}, {"glow", "外围光效"},
}

// leafModuleVersion reads the module version from the moduleManagement snapshot,
// falling back to the moduleVersions map, then the Rust placeholder text.
func (a *App) leafModuleVersion(id string) string {
	if state, ok := a.State["moduleManagement"].(map[string]any); ok {
		if items, ok := state["items"].([]any); ok {
			for _, item := range items {
				if m, ok := item.(map[string]any); ok && m["id"] == id {
					if v, ok := m["version"].(string); ok && v != "" {
						return v
					}
				}
			}
		}
	}
	if versions, ok := a.State["moduleVersions"].(map[string]any); ok {
		if v, ok := versions[id].(string); ok && v != "" {
			return v
		}
	}
	return "尚未读取"
}

func (a *App) moduleManagerBody(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	state, _ := a.State["moduleManagement"].(map[string]any)
	if state == nil {
		state = map[string]any{}
	}
	phase := leafStr(state["phase"], "idle")
	busy := phase == "checking" || phase == "applying"
	staged := phase == "staged"
	Label("每个功能独立更新，CORE 也可以替换", x, y, 19, s.OnSurface, true, w)
	y += 34
	Label("只选择可信的内部 DLL。校验通过后重启安装，启动失败会恢复原模块。", x, y, 12, s.OnSurfaceVariant, false, w)
	y += 32
	settingCard(x, y, w, 132, s.Container)
	Label(leafStr(state["message"], "连接主程序后可以查看模块版本"), x+20, y+16, 13, s.OnSurface, true, w-40)
	Button(p, "刷新模块", x+20, y+66, 142, 42, "刷新模块", "", !busy, !busy, func() {
		a.command("moduleRefresh", nil)
	})
	Button(p, "安装并重启", x+178, y+66, 154, 42, "安装并重启", "", staged, staged, func() {
		a.command("moduleApply", map[string]any{"callerSettingsPid": os.Getpid()})
	})
	Button(p, "取消暂存", x+348, y+66, 142, 42, "取消暂存", "", staged, staged, func() {
		a.command("moduleCancel", nil)
	})
	y += 152
	for _, mod := range leafModules {
		id := mod[0]
		settingCard(x, y, w, 112, s.Container)
		Label(mod[1], x+20, y+15, 17, s.OnSurface, true, w-365)
		Label(fmt.Sprintf("dotisle_%s.dll · %s · API 1", id, a.leafModuleVersion(id)),
			x+20, y+55, 12, s.OnSurfaceVariant, false, w-365)
		// platform::choose_module: native file dialog, then moduleStage {"id","path"}.
		Button(p, "选择替换"+id, x+w-324, y+34, 142, 42, "选择替换 DLL", "", !busy, !busy, func() {
			a.pickModuleDLL(id)
		})
		Button(p, "恢复上一版本"+id, x+w-166, y+34, 146, 42, "恢复上一版本", "", !busy, !busy, func() {
			a.command("moduleRollback", map[string]any{"id": id})
		})
		y += 128
	}
	return y
}
