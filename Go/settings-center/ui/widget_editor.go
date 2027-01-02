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

func (a *App) widgetEditorView() {
	e, p := a.widgetEditor, &a.Palette
	open := true
	dismiss := func() {
		if !e.saving {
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
	dialogBaseCompat(&open, dismiss, func(backdrop, panel ui.Element) {
		t := theme60(p)
		backdrop.Style(style.Background(AlphaCol(0, 0.40)))
		panel.Style(style.Width(560)).Style(style.Height(height))
		modalSurface60(&panel, &t)
		panel.Children(func() {
			icon60("widgets", 24, 22, 20, t.blue).IgnoreInput(true)
			heading60("编辑"+widgetKindLabel(e.kind), 52, 20, 17, t.text, 444)
			shellIconButton60(&t, "widget-editor-close", "关闭组件编辑", "close", 514, 16, 28, dismiss)
			rule60(&t, 24, 60, 512)
			a.dialogField(p, 24, 74, 512, "标题", &e.title, 60)
			if e.field == "text" {
				ui.Box().Style(
					style.Position(style.Absolute), style.Left(24), style.Top(154), style.Width(512), style.Height(124),
					style.Radius(10), style.Background(Col(t.inset)),
					hairline60(&t),
				).IgnoreInput(true)
				label60(e.label, 38, 162, 11.5, t.secondary, 500, 484)
				valSig := ui.NewSignal(e.value)
				ui.Effect(func() { e.value = valSig.Get() })
				ui.TextAreaBase(valSig).MaxLength(e.limit).Style(
					style.Position(style.Absolute), style.Left(38), style.Top(186), style.Width(484), style.Height(82),
					style.Font(UIFont), style.FontSize(13.5), style.TextColor(Col(t.text)),
					style.Background(style.Transparent), style.BorderWidth(0), style.BorderColor(style.Transparent),
				)
			} else if e.field != "" {
				a.dialogField(p, 24, configTop, 512, e.label, &e.value, e.limit)
			}
			if e.kind == "appFolder" {
				a.appFolderEditorFields(p, e, configTop+dialogFieldHeight+14)
			}
			a.dialogField(p, 24, errorTop-76, 250, "不透明度（5–100%）", &e.opacity, 3)
			a.dialogField(p, 286, errorTop-76, 250, "缩放（75–200%）", &e.scale, 3)
			if e.material == "colorCard" {
				colorRowY := errorTop - 130
				defRGB := widgetDefaultCardColorRGB(e.kind)
				curRGB := defRGB
				colorText := "自动语义色"
				if parsed, ok := parseHexColor(e.cardColor); ok {
					curRGB = parsed
					colorText = strings.ToUpper(e.cardColor)
				}
				label60("彩卡颜色", 24, colorRowY+10, 12, t.secondary, 500, 68)
				ui.Box().Style(
					style.Position(style.Absolute), style.Left(98), style.Top(colorRowY+6),
					style.Width(28), style.Height(28), style.Radius(8),
					style.Background(Col(curRGB)),
					hairline60(&t),
				).IgnoreInput(true)
				pickerKey := "widget-editor-color-" + e.id
				pickBtn := Button60(&t, pickerKey, 136, colorRowY+4, 152, 32, colorText, "", ButtonKindSecondary, !e.saving, func() {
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
					Button60(&t, "widget-editor-color-reset", 296, colorRowY+4, 88, 32, "恢复自动", "", ButtonKindText, !e.saving, func() {
						e.cardColor = ""
						a.Refresh()
					})
				}
			}
			if e.err != "" {
				label60(e.err, 24, errorTop, 12, t.red, 500, 512)
			}
			rule60(&t, 24, height-64, 512)
			Button60(&t, "取消编辑组件", 336, height-50, 92, 34, "取消", "", ButtonKindSecondary, !e.saving, dismiss).Label("取消编辑组件")
			Button60(&t, "保存桌面组件", 436, height-50, 100, 34, "保存", "check", ButtonKindPrimary, !e.saving && a.Connected, func() { a.saveWidgetEditor(e) }).Label("保存桌面组件")
		})
	})
	if !open && !e.saving {
		a.widgetEditor = nil
	}
}
