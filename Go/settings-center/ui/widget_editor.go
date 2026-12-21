package ui

import (
	"math"
	"strconv"
	"strings"
	"time"

	"dotisle/settings/island"
	"github.com/egoist/mygo/ui"
)

type widgetEditorState struct {
	id, kind, title, value, field, label, err string
	config                                    map[string]any
	limit                                     int
	saving                                    bool
	appFolder                                 appFolderEditor
	opacity, scale                            string
	minimum, maximum, initial                 int
	dropzoneMode, dropzoneAction, dropzoneMax string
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
		e := &widgetEditorState{id: id, kind: stateString(item, "", "kind"), config: map[string]any{}}
		if config, ok := item["config"].(map[string]any); ok {
			for key, value := range config {
				e.config[key] = value
			}
		}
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
		case "weather", "daylight":
			e.field, e.label, e.limit = "city", "城市 · 可附省份或国家", 100
		case "worldClock":
			e.field, e.label, e.limit = "city", "城市 · 北京 / 东京 / 伦敦 / 纽约 / 悉尼 / UTC", 20
		case "storage":
			e.field, e.label, e.limit = "drive", "盘符 · 如 C: 或 D:", 3
		case "launcher":
			e.field, e.label, e.limit = "target", "程序、文件夹路径或 HTTPS 网页", 2048
		case "photoFrame":
			e.field, e.label, e.limit = "folder", "文件夹路径", 512
		case "dropzone":
			e.field, e.label, e.limit = "folder", "目标文件夹路径（可选）", 512
			shelfState, _ := a.State["shelf"].(map[string]any)
			e.dropzoneMode = stateString(e.config, stateString(shelfState, "copy", "mode"), "transferMode")
			if e.dropzoneMode != "move" {
				e.dropzoneMode = "copy"
			}
			e.dropzoneAction = stateString(e.config, "stage", "dropAction")
			if e.dropzoneAction != "copy" && e.dropzoneAction != "move" {
				e.dropzoneAction = "stage"
			}
			maxItems := 20
			if n, ok := stateFloat(e.config, "maxItems"); ok && n >= 1 && n <= 100 {
				maxItems = int(n)
			} else if n, ok := stateFloat(shelfState, "maxItems"); ok && n >= 1 && n <= 100 {
				maxItems = int(n)
			}
			e.dropzoneMax = strconv.Itoa(maxItems)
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
	dropzoneMaxItems := 20
	if e.kind == "dropzone" {
		n, err := strconv.Atoi(strings.TrimSpace(e.dropzoneMax))
		if err != nil || n < 1 || n > 100 {
			e.err = "暂存上限请输入 1–100 之间的整数"
			return
		}
		dropzoneMaxItems = n
	}
	e.saving = true
	config := map[string]any{}
	for key, value := range e.config {
		config[key] = value
	}
	config["title"] = e.title
	if e.field != "" {
		config[e.field] = value
	}
	if e.kind == "appFolder" {
		config["items"] = appItems
	}
	if e.kind == "dropzone" {
		config["transferMode"] = e.dropzoneMode
		config["dropAction"] = e.dropzoneAction
		config["maxItems"] = dropzoneMaxItems
	}
	a.startAsync(func() {
		reply, err := island.Request("widgetUpdate", map[string]any{"id": e.id, "config": config, "opacity": float64(opacity) / 100, "scale": float64(scale) / 100})
		if err == nil && reply["success"] == true && e.kind == "dropzone" {
			_, _ = island.Request("shelfSetMode", map[string]any{"mode": e.dropzoneMode, "maxItems": dropzoneMaxItems})
		}
		a.applyAsync(func() {
			if a.widgetEditor != e {
				return
			}
			e.saving = false
			if err != nil {
				e.err = a.inlineMappedError("组件编辑", "保存组件设置", err)
			} else if reply["success"] != true {
				e.err = a.inlineBackendError("组件编辑", "保存组件设置", stateString(reply, "保存失败，请重试", "message"))
			} else {
				a.widgetEditor = nil
			}
		})
	})
}

func (a *App) widgetEditorView(c *ui.Context) {
	e, p := a.widgetEditor, &a.Palette
	s := &p.Scheme
	open := true
	const configTop float32 = 158
	winW, winH := c.Size()
	dw := min(float32(560), max(float32(360), winW-32))
	innerW := dw - 56
	halfW := (innerW - 16) / 2
	rightX := 28 + halfW + 16
	height, errorTop := float32(416), float32(298)
	if e.kind == "appFolder" {
		height, errorTop = 540, 440
	} else if e.kind == "dropzone" {
		height, errorTop = 544, 444
	}
	height += 78
	errorTop += 78
	height = min(height, max(float32(360), winH-32))
	errorTop = min(errorTop, height-118)
	ui.DialogBase(c, &open, func(backdrop, panel ui.Element) {
		backdrop.Background(AlphaCol(0, .4))
		panel.Width(dw).Height(height)
		if e.kind == "appFolder" {
			setupDialogStyle(&panel, p)
		} else {
			overlayStyle(&panel, p)
		}
		panel.Children(func() {
			Label(c, "编辑"+widgetKindLabel(e.kind), 28, 24, 20, s.OnSurface, true, innerW)
			a.dialogField(c, p, 28, 78, innerW, "标题", &e.title, 60)
			if e.field == "text" {
				field := ui.Box(c).Absolute().Left(28).Top(158).Width(innerW).Height(122)
				surfaceStyle(&field, p, s.Container, FieldRadius)
				Label(c, e.label, 42, 166, 12, s.OnSurfaceVariant, true, innerW-28)
				ui.TextAreaBase(c, &e.value).Absolute().Left(42).Top(190).Width(innerW - 28).Height(78).Font(UIFont).FontSize(14).TextColor(Col(s.OnSurface)).MaxLength(e.limit)
			} else if e.field != "" {
				a.dialogField(c, p, 28, configTop, innerW, e.label, &e.value, e.limit)
			}
			if e.kind == "appFolder" {
				a.appFolderEditorFields(c, p, e, configTop+dialogFieldHeight+14, innerW)
			}
			if e.kind == "dropzone" {
				y := configTop + dialogFieldHeight + 14
				modeBtnW := (halfW - 8) / 2
				Label(c, "默认拖出模式", 28, y, 12, s.OnSurfaceVariant, true, halfW)
				Button(c, p, "暂存复制模式", 28, y+22, modeBtnW, 34, "复制 (Copy)", "", e.dropzoneMode != "copy", !e.saving, func() { e.dropzoneMode = "copy" })
				Button(c, p, "暂存移动模式", 28+modeBtnW+8, y+22, modeBtnW, 34, "移动 (Move)", "", e.dropzoneMode != "move", !e.saving, func() { e.dropzoneMode = "move" })
				a.dialogField(c, p, rightX, y, halfW, "暂存上限（1–100 项）", &e.dropzoneMax, 3)

				y2 := y + 72
				actW := (innerW - 24) / 3
				Label(c, "拖入目标目录行为", 28, y2, 12, s.OnSurfaceVariant, true, innerW)
				Button(c, p, "仅暂存引用", 28, y2+22, actW, 34, "仅暂存引用", "", e.dropzoneAction != "stage", !e.saving, func() { e.dropzoneAction = "stage" })
				Button(c, p, "自动复制到目录", 28+actW+12, y2+22, actW, 34, "复制到目标目录", "", e.dropzoneAction != "copy", !e.saving, func() { e.dropzoneAction = "copy" })
				Button(c, p, "自动移动到目录", 28+2*(actW+12), y2+22, actW, 34, "移动到目标目录", "", e.dropzoneAction != "move", !e.saving, func() { e.dropzoneAction = "move" })
			}
			a.dialogField(c, p, 28, errorTop-76, halfW, "不透明度（5–100%）", &e.opacity, 3)
			a.dialogField(c, p, rightX, errorTop-76, halfW, "缩放（75–200%）", &e.scale, 3)
			if e.err != "" {
				Label(c, e.err, 28, errorTop, 12, s.Error, false, innerW)
			}
			Button(c, p, "取消编辑组件", dw-244, height-68, 96, 40, "取消", "", true, !e.saving, func() { open = false })
			Button(c, p, "保存桌面组件", dw-136, height-68, 108, 40, "保存", "", false, !e.saving && a.Connected, func() { a.saveWidgetEditor(e) })
		})
	})
	if !open && !e.saving {
		a.widgetEditor = nil
	}
}
