package ui

import (
	"math"
	"strconv"
	"strings"
	"time"

	"dotisle/settings/island"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type widgetEditorState struct {
	id, kind, material, cardColor, title, value, field, label, err string
	config                                                         map[string]any
	limit                                                          int
	saving                                                         bool
	appFolder                                                      appFolderEditor
	opacity, scale                                                 string
	minimum, maximum, initial                                      int
}

func (a *App) openWidgetEditor(id string) {
	if !a.extensionEnabled(PageWidgets) {
		return
	}
	items, _ := a.State["desktopWidgets"].([]any)
	for _, raw := range items {
		item, ok := raw.(map[string]any)
		if !ok || stateString(item, "", "id") != id {
			continue
		}
		e := &widgetEditorState{
			id:       id,
			kind:     stateString(item, "", "kind"),
			material: normalizeWidgetMaterial(stateString(item, "", "material"), a.Prefs.Dark),
			config:   map[string]any{},
		}
		if config, ok := item["config"].(map[string]any); ok {
			for key, value := range config {
				e.config[key] = value
			}
		}
		e.cardColor = strings.TrimSpace(stateString(e.config, "", "cardColor"))
		opacity, ok := stateFloat(item, "opacity")
		if _, scaled := item["scale"]; !ok || (!scaled && math.Abs(opacity-0.88) < 0.001) {
			opacity = 1
		}
		scale, ok := stateFloat(item, "scale")
		if !ok {
			scale = 1.25
		}
		e.opacity = strconv.Itoa(int(math.Round(opacity * 100)))
		e.scale = strconv.Itoa(int(math.Round(scale * 100)))
		e.title = stateString(e.config, "", "title")
		switch e.kind {
		case "note":
			e.field, e.label, e.limit = "text", "便签内容", 500
		case "anniversary", "countdown":
			e.field, e.label, e.limit = "date", "日期 · YYYY-MM-DD", 10
		case "schedule":
			e.field, e.label, e.limit = "deadline", "日期与时间 · YYYY-MM-DD HH:mm", 16
		case "pomodoro", "focus":
			e.field, e.label, e.limit = "minutes", "专注时长（1–240 分钟）", 3
			e.minimum, e.maximum, e.initial = 1, 240, 25
		case "waterGoal", "hydration":
			e.field, e.label, e.limit = "goalMl", "每日饮水目标（毫升）", 5
			e.minimum, e.maximum, e.initial = 1, 20000, 2000
			plugins, _ := a.State["reminderPlugins"].(map[string]any)
			water, _ := plugins["hydration"].(map[string]any)
			if goal, ok := stateFloat(water, "dailyGoalMl"); ok {
				e.initial = int(goal)
			}
		case "habitTracker":
			e.field, e.label, e.limit = "goal", "每日打卡次数（1–999）", 3
			e.minimum, e.maximum, e.initial = 1, 999, 1
		case "screenTime", "focusStats", "activityRings":
			e.field, e.label, e.limit = "minutes", "每日目标（1–1440 分钟）", 4
			e.minimum, e.maximum, e.initial = 1, 1440, 60
		case "weather", "weatherForecast", "daylight":
			e.field, e.label, e.limit = "city", "城市 · 可附省份或国家", 100
		case "squareClock":
			e.field, e.label, e.limit = "faceStyle", "表盘风格 · square / digitalRim / minimal / classic", 20
		case "glassClock":
			e.field, e.label, e.limit = "faceStyle", "立体玻璃风格 · sculpted / stacked / editorial / capsule / rim", 20
		case "quickToggle":
			e.field, e.label, e.limit = "toggleKind", "开关类型 · wifi / bluetooth / mute / focus / display / power", 20
		case "worldClock":
			e.field, e.label, e.limit = "city", "城市 · 北京 / 东京 / 伦敦 / 纽约 / 悉尼 / UTC", 20
		case "storage":
			e.field, e.label, e.limit = "drive", "盘符 · 如 C: 或 D:", 3
		case "launcher":
			e.field, e.label, e.limit = "target", "程序、文件夹路径或 HTTPS 网页", 2048
		case "photoFrame", "dropzone":
			e.field, e.label, e.limit = "folder", "文件夹路径", 512
		case "quote":
			e.field, e.label, e.limit = "text", "自定义日签语录（留空使用内置语录）", 200
		case "appFolder":
			e.field, e.label, e.limit = "caption", "网格模式 · 输入 4（2×2）或 9（3×3）", 2
			e.appFolder.items = strings.Join(appFolderConfigItems(e.config), "\n")
		}
		e.value = stateString(e.config, "", e.field)
		if e.maximum > 0 {
			e.value = strconv.Itoa(e.initial)
			if n, ok := stateFloat(e.config, e.field); ok {
				e.value = strconv.Itoa(int(n))
			}
		}
		a.clearWidgetEditorSignals()
		a.widgetEditor = e
		return
	}
	a.pushToast("组件已移除")
}

func (a *App) saveWidgetEditor(e *widgetEditorState) {
	if a.Win == nil || e.saving {
		return
	}
	opacity, errOpacity := strconv.Atoi(strings.TrimSpace(e.opacity))
	scale, errScale := strconv.Atoi(strings.TrimSpace(e.scale))
	if errOpacity != nil || opacity < 5 || opacity > 100 || errScale != nil || scale < 75 || scale > 200 {
		e.err = "不透明度请输入 5–100，缩放请输入 75–200"
		return
	}
	var value any = strings.TrimSpace(e.value)
	if e.maximum > 0 {
		n, err := strconv.Atoi(value.(string))
		if err != nil || n < e.minimum || n > e.maximum {
			e.err = "请输入有效范围内的整数"
			return
		}
		value = n
	} else if value != "" {
		text := value.(string)
		switch e.field {
		case "drive":
			drive := strings.ToUpper(strings.TrimRight(text, ":/\\"))
			if len(drive) != 1 || drive[0] < 'A' || drive[0] > 'Z' {
				e.err = "请输入盘符，例如 D:"
				return
			}
			value = drive + ":"
		case "date", "deadline":
			layout := "2006-01-02"
			if e.field == "deadline" {
				layout += " 15:04"
			}
			if _, err := time.ParseInLocation(layout, text, time.Local); err != nil {
				e.err = "日期或时间无效"
				return
			}
		}
	}
	var appItems []string
	if e.kind == "appFolder" {
		var err string
		appItems, err = parseAppFolderEditorItems(e.appFolder.items)
		if err != "" {
			e.err = err
			return
		}
	}
	e.saving = true
	config := map[string]any{}
	for key, value := range e.config {
		config[key] = value
	}
	config["title"] = e.title
	if e.material == "colorCard" {
		config["cardColor"] = strings.TrimSpace(e.cardColor)
	}
	if e.field != "" {
		config[e.field] = value
	}
	if e.kind == "appFolder" {
		config["items"] = appItems
	}
	a.startAsync(func() {
		reply, err := island.Request("widgetUpdate", map[string]any{"id": e.id, "config": config, "opacity": float64(opacity) / 100, "scale": float64(scale) / 100})
		a.applyAsync(func() {
			if a.widgetEditor != e {
				return
			}
			e.saving = false
			if err != nil {
				e.err = err.Error()
			} else if reply["success"] != true {
				e.err = stateString(reply, "保存失败，请重试", "message")
			} else {
				a.clearWidgetEditorSignals()
				a.widgetEditor = nil
			}
		})
	}, func(any) {
		if a.widgetEditor != e {
			return
		}
		e.saving = false
		e.err = "保存组件配置时发生内部异常，请重试"
	})
}

func (a *App) clearWidgetEditorSignals() {
	a.clearNamedStringSignalsWithPrefix("widget-editor-text-")
	a.clearNamedStringSignalsWithPrefix("app-folder-items-")
}

func (a *App) widgetEditorView() {
	e, p := a.widgetEditor, &a.Palette
	s := &p.Scheme
	open := true
	dismiss := func() {
		if !e.saving {
			a.clearWidgetEditorSignals()
			a.widgetEditor = nil
			a.requestRebuild()
		}
	}
	const configTop float32 = 158
	height, errorTop := float32(416), float32(298)
	if e.kind == "appFolder" {
		height, errorTop = 540, 440
	}
	height += 78
	errorTop += 78
	if e.material == "colorCard" {
		height += 54
		errorTop += 54
	}
	// TODO(mygo 1.0): ui.DialogBase takes a signal in 1.0, not a pointer: keep open in a *ui.Signal and pass it
	dialogBaseCompat(&open, dismiss, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(style.Background(AlphaCol(0, .4)))
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(style.Width(560)).Style(style.Height(height))
		if e.kind == "appFolder" {
			setupDialogStyle(&panel, p)
		} else {
			overlayStyle(&panel, p)
		}
		panel.Children(func() {
			Label("编辑"+widgetKindLabel(e.kind), 28, 24, 20, s.OnSurface, true, 480)
			a.dialogField(p, 28, 78, 504, "标题", &e.title, 60)
			// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			if e.field == "text" {
				field := ui.Box().Style(style.Position(style.Absolute), style.Left(28), style.Top(158), style.Width(504), style.Height(122))
				surfaceStyle(&field, p, s.Container, FieldRadius)
				Label(e.label, 42, 166, 12, s.OnSurfaceVariant, true, 476)
				a.persistentTextArea("widget-editor-text-"+e.id, &e.value, false, e.limit,
					style.Position(style.Absolute), style.Left(42), style.Top(190), style.Width(476), style.Height(78), style.Font(UIFont), style.FontSize(14), style.TextColor(Col(s.OnSurface)))
			} else if e.field != "" {
				a.dialogField(p, 28, configTop, 504, e.label, &e.value, e.limit)
			}
			if e.kind == "appFolder" {
				a.appFolderEditorFields(p, e, configTop+dialogFieldHeight+14)
			}
			a.dialogField(p, 28, errorTop-76, 244, "不透明度（5–100%）", &e.opacity, 3)
			a.dialogField(p, 288, errorTop-76, 244, "缩放（75–200%）", &e.scale, 3)
			if e.material == "colorCard" {
				colorRowY := errorTop - 130
				defRGB := widgetDefaultCardColorRGB(e.kind)
				curRGB := defRGB
				colorText := "自动语义色"
				if parsed, ok := parseHexColor(e.cardColor); ok {
					curRGB = parsed
					colorText = strings.ToUpper(e.cardColor)
				}
				Label("彩卡颜色", 28, colorRowY+10, 12, s.OnSurfaceVariant, true, 68)
				ui.Box().Style(
					style.Position(style.Absolute), style.Left(102), style.Top(colorRowY+6),
					style.Width(28), style.Height(28), style.Radius(8),
					style.Background(Col(curRGB)),
					style.BorderWidth(1), style.BorderColor(AlphaCol(s.OnSurface, 0.16)),
				).IgnoreInput(true)
				pickerKey := "widget-editor-color-" + e.id
				pickBtn := Button(p, pickerKey, 140, colorRowY+4, 152, 32, colorText, "", true, !e.saving, func() {
					a.openPickerCallback(pickerKey, widgetKindLabel(e.kind)+" · 彩卡颜色", curRGB, defRGB, func(hex string) {
						e.cardColor = hex
						a.Refresh()
					}, func() {
						e.cardColor = ""
						a.Refresh()
					})
				})
				a.anchorPicker(pickBtn, pickerKey)
				if e.cardColor != "" {
					Button(p, "widget-editor-color-reset", 302, colorRowY+4, 88, 32, "恢复自动", "", true, !e.saving, func() {
						e.cardColor = ""
						a.Refresh()
					})
				}
			}
			if e.err != "" {
				Label(e.err, 28, errorTop, 12, s.Error, false, 504)
			}
			Button(p, "取消编辑组件", 316, height-68, 96, 40, "取消", "", true, !e.saving, dismiss)
			Button(p, "保存桌面组件", 424, height-68, 108, 40, "保存", "", false, !e.saving && a.Connected, func() { a.saveWidgetEditor(e) })
		})
	})
	if !open && !e.saving {
		a.widgetEditor = nil
	}
}
