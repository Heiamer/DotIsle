package ui

import (
	"strconv"
	"strings"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

func (a *App) plugins() []map[string]any {
	out := []map[string]any{}
	raw, _ := a.State["plugins"].([]any)
	for _, value := range raw {
		if p, ok := value.(map[string]any); ok {
			out = append(out, p)
		}
	}
	return out
}
func pluginBlocks(p map[string]any, surface string) []any {
	views, _ := p["views"].(map[string]any)
	blocks, _ := views[surface].([]any)
	return blocks
}
func (a *App) pluginByID(id string) map[string]any {
	for _, p := range a.plugins() {
		if p["id"] == id {
			return p
		}
	}
	return nil
}
func (a *App) pluginCardIDs() []string {
	out := []string{}
	for _, p := range a.plugins() {
		key := "plugin:" + stateString(p, "", "id")
		if p["enabled"] == true && stateString(p, "", "error") == "" && len(pluginBlocks(p, "overview")) > 0 && prefs.ValidPluginKey(key) {
			out = append(out, key)
		}
	}
	return out
}
func (a *App) addPluginCard(id string) {
	key := "plugin:" + id
	if !prefs.ValidPluginKey(key) {
		return
	}
	a.loadCenterLayout()
	cards := a.layout.OverviewCards
	if cards == nil {
		cards = defaultCards60
	}
	if containsString(cards, key) {
		a.pushToast("已经添加到概览")
		return
	}
	a.layout.OverviewCards = append(append([]string{}, cards...), key)
	a.saveCenterLayout60()
	a.pushToast("已添加到概览")
}
func (a *App) pluginsPage(c *ui.Context, x, y, w float32) float32 {
	p := &a.Palette
	t := theme60(p)
	y = a.overviewPluginRow(c, x, y, w)
	if a.extensionEnabled(PageQuota60) {
		y = a.quotaPluginRow(c, x, y, w)
	}
	if a.extensionEnabled(PageMail60) {
		y = a.mailPluginRow(c, x, y, w)
	}
	label60(c, "插件积木", x, y+4, 22, t.text, 600, w-172)
	Button60(c, &t, "plugin-install", x+w-156, y, 156, 38, "添加本地插件", "add", 0, a.Connected, func() {
		a.choosePluginFolder()
	}).Label("安装插件")
	label60(c, "将自己的内容放到灵动岛、概览和桌面。", x, y+44, 12, t.secondary, 400, w)
	label60(c, "选择插件文件夹即可连接；修改清单与数据后自动刷新。", x, y+66, 11, t.muted, 400, w)
	y += 106
	if err := stateString(a.State, "", "pluginError"); err != "" {
		label60(c, err, x, y, 12, t.red, 400, w)
		y += 36
	}
	entries := a.plugins()
	if len(entries) == 0 {
		card60(c, &t, x, y, w, 192, themes.RadiusCard60)
		label60(c, "从第一块积木开始", x+22, y+24, 18, t.text, 600, w-44)
		label60(c, "开发文档：docs/PLUGIN-DEVELOPMENT.md", x+22, y+62, 12, t.secondary, 400, w-44)
		label60(c, "内附示例：Examples/hello", x+22, y+88, 12, t.secondary, 400, w-44)
		Button60(c, &t, "plugin-open-examples", x+22, y+126, 176, 38, "打开 Examples 目录", "folder", 1, true, func() {
			a.openPluginExamplesDir()
		}).Label("打开示例目录")
		return a.lightweightPluginsSection(c, p, x, y+212, w)
	}
	for _, entry := range entries {
		id := stateString(entry, "", "id")
		name := stateString(entry, id, "name")
		enabled := entry["enabled"] == true
		err := stateString(entry, "", "error")
		if y+192 < a.scrollY() || y > a.scrollY()+float32(clipH) {
			y += 208
			continue
		}
		card60(c, &t, x, y, w, 192, themes.RadiusCard60)
		label60(c, name, x+22, y+20, 17, t.text, 600, w-240)
		label60(c, id+" · "+stateString(entry, "", "version"), x+22, y+48, 11, t.muted, 400, w-240)
		detail := stateString(entry, "", "description")
		color := t.secondary
		if err != "" {
			detail = err
			color = t.red
		}
		label60(c, detail, x+22, y+78, 12, color, 400, w-44)
		Button60(c, &t, "plugin-toggle-"+id, x+w-204, y+18, 84, 34, pluginChoice(enabled, "停用", "启用"), "", 1, a.Connected, func() {
			a.command("pluginEnable", map[string]any{"id": id, "enabled": !enabled})
		}).Label("启停插件 " + id)
		Button60(c, &t, "plugin-remove-"+id, x+w-108, y+18, 86, 34, "移除", "delete", 2, a.Connected, func() {
			a.command("pluginRemove", map[string]any{"id": id})
		}).Label("移除插件 " + id)
		bx := x + 22
		if len(pluginBlocks(entry, "island")) > 0 {
			label60(c, pluginChoice(enabled, "灵动岛 · 已接入", "灵动岛 · 已停用"), bx, y+136, 12, t.blue, 500, 168)
			bx += 174
		}
		if a.extensionEnabled(PageWidgets) && len(pluginBlocks(entry, "overview")) > 0 {
			Button60(c, &t, "plugin-add-ov-"+id, bx, y+126, 136, 36, "添加到概览", "add", 1, enabled && err == "", func() {
				a.addPluginCard(id)
			}).Label("添加插件到概览 " + id)
			bx += 148
		}
		if a.extensionEnabled(PageWidgets) && len(pluginBlocks(entry, "desktop")) > 0 {
			Button60(c, &t, "plugin-add-desk-"+id, bx, y+126, 136, 36, "添加到桌面", "add", 1, a.Connected && enabled && err == "" && a.widgetCount() < 16, func() {
				a.command("widgetAdd", map[string]any{"kind": "plugin", "size": "large", "config": map[string]any{"pluginId": id, "title": name}})
			}).Label("添加插件到桌面 " + id)
		}
		y += 208
	}
	return a.lightweightPluginsSection(c, p, x, y+12, w)
}

func reminderMinutes(text string) (int, bool) {
	text = strings.TrimSpace(text)
	for _, c := range text {
		if c < '0' || c > '9' {
			return 0, false
		}
	}
	v, err := strconv.Atoi(text)
	return v, err == nil && v >= 1 && v <= 1440
}

func hydrationAmounts(goalText, servingText string) (int, int, bool) {
	goal, e1 := strconv.Atoi(strings.TrimSpace(goalText))
	serving, e2 := strconv.Atoi(strings.TrimSpace(servingText))
	return goal, serving, e1 == nil && e2 == nil && goal >= 100 && goal <= 10000 && serving >= 10 && serving <= 3000 && serving <= goal
}

func (a *App) hydrationPlanRows(c *ui.Context, p *Palette, x, y, w float32, value map[string]any, available bool) {
	t := theme60(p)
	goal, serving := &a.reminderFields[2], &a.reminderFields[3]
	for i, item := range []struct {
		key, label string
		draft      *leafEditField
	}{{"goalMl", "每日总目标（mL）", goal}, {"servingMl", "每次喝多少（mL）", serving}} {
		stored, ok := stateFloat(value, item.key)
		native := ""
		if ok && stored > 0 {
			native = strconv.Itoa(int(stored))
		}
		if !item.draft.seeded || native != item.draft.lastNative {
			item.draft.text, item.draft.lastNative, item.draft.seeded = native, native, true
		}
		fieldWidth := min(float32(156), (w-155)/2)
		left := x + 22 + float32(i)*(fieldWidth+12)
		label60(c, item.label, left, y+134, 12, t.secondary, 400, fieldWidth)
		input := ui.TextInput(c.Key("plugin-hydr-"+item.key), &item.draft.text).Absolute().Left(left).Top(y+156).Width(fieldWidth).Height(40).
			FontSize(14).TextColor(Col(t.text)).Label(item.label).MaxLength(5).
			Radius(20).Background(Col(t.inset)).Padding(0, 14, 0, 14)
		if c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99 || t.dark {
			input.Border(1, Col(t.border))
		}
		if input.Focused() {
			input.Border(1.5, Col(t.blue))
		}
		if !available {
			input.Disabled(true)
		}
	}
	g, per, valid := hydrationAmounts(goal.text, serving.text)
	changed := strconv.Itoa(g) != goal.lastNative || strconv.Itoa(per) != serving.lastNative
	fieldWidth := min(float32(156), (w-155)/2)
	Button60(c, &t, "plugin-hydr-save", x+58+2*fieldWidth, y+156, 84, 40, "保存目标", "", 0, available && valid && changed, func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "goalMl": g, "servingMl": per})
	}).Label("保存喝水目标")
	stats, _ := a.State["hydrationToday"].(map[string]any)
	drank, _ := stateFloat(stats, "drankMl")
	storedGoal, goalKnown := stateFloat(value, "goalMl")
	storedServing, servingKnown := stateFloat(value, "servingMl")
	progress := "今日进度 · 暂不可用"
	if available && goalKnown {
		progress = "今日已喝 " + strconv.Itoa(int(drank)) + " / " + strconv.Itoa(int(storedGoal)) + " mL"
		if drank >= storedGoal {
			progress += " · 已达标"
		}
	}
	label60(c, progress, x+22, y+218, 13, t.text, 600, w-188)
	text := "记录喝水"
	if servingKnown {
		text = "记录 " + strconv.Itoa(int(storedServing)) + " mL"
	}
	Button60(c, &t, "plugin-hydr-record", x+w-154, y+208, 132, 36, text, "", 0, available && servingKnown, func() {
		a.command("hydrationRecord", nil)
	}).Label("记录一次喝水")
}

func (a *App) reminderPluginRows(c *ui.Context, x, y, w float32) float32 {
	p := &a.Palette
	t := theme60(p)
	label60(c, "内置插件", x, y, 22, t.text, 600, w)
	y += 44
	values, _ := a.State["reminderPlugins"].(map[string]any)
	for i, plugin := range [...]struct{ id, name, detail string }{
		{"sedentary", "久坐提醒", "连续用机时计时；离席后重新计时。"},
		{"hydration", "喝水提醒", "累计活跃用机时间；离席期间暂停。"},
	} {
		height := float32(138)
		if plugin.id == "hydration" {
			height = 263
		}
		if y+height < a.scrollY() || y > a.scrollY()+float32(clipH) {
			y += height + 12
			continue
		}
		value, supported := values[plugin.id].(map[string]any)
		available := a.Connected && supported
		minutes, hasMinutes := stateFloat(value, "minutes")
		configured := ""
		if hasMinutes && minutes >= 1 && minutes <= 1440 {
			configured = strconv.Itoa(int(minutes))
		}
		f := &a.reminderFields[i]
		if !f.seeded || configured != f.lastNative {
			f.text, f.lastNative, f.seeded = configured, configured, true
		}
		card60(c, &t, x, y, w, height, themes.RadiusCard60)
		label60(c, plugin.name, x+22, y+17, 17, t.text, 600, w-151)
		label60(c, plugin.detail, x+22, y+47, 12, t.secondary, 400, w-44)
		on := value["enabled"] == true
		toggle := pluginChoice(on, "停用", "启用")
		variant := 1
		if on {
			variant = 0
		}
		Button60(c, &t, "plugin-rem-toggle-"+plugin.id, x+w-102, y+14, 80, 34, toggle, "", variant, available && (on || configured != ""), func() {
			a.command("reminderPluginConfigure", map[string]any{"id": plugin.id, "enabled": !on})
		}).Label(toggle + plugin.name)
		fieldWidth := min(float32(156), w-175)
		input := ui.TextInput(c.Key("plugin-rem-min-"+plugin.id), &f.text).Absolute().Left(x+22).Top(y+78).Width(fieldWidth).Height(40).
			FontSize(14).TextColor(Col(t.text)).Placeholder("1–1440 分钟").Label(plugin.name+"间隔分钟数").
			Radius(20).Background(Col(t.inset)).Padding(0, 14, 0, 14)
		if c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99 || t.dark {
			input.Border(1, Col(t.border))
		}
		if input.Focused() {
			input.Border(1.5, Col(t.blue))
		}
		if !available {
			input.Disabled(true)
		}
		v, valid := reminderMinutes(f.text)
		canSave := available && valid && strconv.Itoa(v) != configured
		save := func() {
			a.command("reminderPluginConfigure", map[string]any{"id": plugin.id, "minutes": v})
		}
		if canSave && input.Submitted() {
			save()
		}
		label60(c, "分钟", x+30+fieldWidth, y+90, 12, t.secondary, 400, 32)
		Button60(c, &t, "plugin-rem-save-"+plugin.id, x+70+fieldWidth, y+78, 76, 40, "保存", "", 0, canSave, save).Label("保存" + plugin.name + "间隔")
		if plugin.id == "hydration" {
			a.hydrationPlanRows(c, p, x, y, w, value, available)
		}
		y += height + 12
	}
	return y + 22
}
func (a *App) setOverviewScrollPlugin(enabled bool) {
	a.loadOverview()
	a.overview.config.ScrollPlugin = enabled
	if !enabled && a.overview.config.View == "scroll" {
		a.cancelOverviewGesture()
		a.overview.edit = false
		a.overview.config.View = "cards"
		a.Scroll[PageHome] = ui.ScrollState{}
	}
	a.saveOverview()
}

func (a *App) overviewPluginRow(c *ui.Context, x, y, w float32) float32 {
	p := &a.Palette
	t := theme60(p)
	a.loadOverview()
	enabled := a.overview.config.ScrollPlugin
	const height = 132
	if y+height < a.scrollY() || y > a.scrollY()+float32(clipH) {
		return y + height + 12
	}
	card60(c, &t, x, y, w, height, themes.RadiusCard60)
	label60(c, "滚动视图", x+22, y+18, 17, t.text, 600, w-151)
	label60(c, "概览中按滚轮切换整页卡片。", x+22, y+46, 12, t.secondary, 400, w-44)
	toggle := pluginChoice(enabled, "停用", "启用")
	variant := 1
	if enabled {
		variant = 0
	}
	Button60(c, &t, "plugin-ov-scroll", x+w-102, y+16, 80, 34, toggle, "", variant, true, func() {
		a.setOverviewScrollPlugin(!enabled)
	}).Label(toggle + "滚动视图")
	detail := "启用后概览顶部出现“卡片视图 / 滚动视图”切换"
	if enabled {
		detail = "已启用 · 概览顶部可切换卡片与滚动视图"
	}
	label60(c, detail, x+22, y+80, 12, t.muted, 400, w-44)
	return y + height + 12
}
func (a *App) pluginCard(c *ui.Context, r overviewRect) {
	id := strings.TrimPrefix(r.key, "plugin:")
	p := a.pluginByID(id)
	t := theme60(&a.Palette)
	title := stateString(p, id, "name")
	a.cardHeader(c, r, title)
	IconButton(c, &a.Palette, "管理插件 "+id, r.x+r.w-50, r.y+10, 32, 32, "more_horiz", false, true, func() { a.navigate(PagePlugins) })
	if p["enabled"] != true || stateString(p, "", "error") != "" {
		label60(c, "插件未启用或已移除", r.x+20, r.y+80, 13, t.secondary, 400, r.w-40)
		return
	}
	a.drawPluginBlocks(c, id, pluginBlocks(p, "overview"), r.x+20, r.y+58, r.w-40, r.h-74)
}
func (a *App) drawPluginBlocks(c *ui.Context, pluginID string, blocks []any, x, y, w, h float32) {
	t := theme60(&a.Palette)
	total := float32(0)
	var buttons []map[string]any
	blockHeight := func(kind string) float32 {
		switch kind {
		case "metric":
			return 56
		case "progress":
			return 40
		case "divider":
			return 12
		}
		return 28
	}
	for _, v := range blocks {
		b, _ := v.(map[string]any)
		if b["kind"] == "button" {
			buttons = append(buttons, b)
			continue
		}
		total += blockHeight(stateString(b, "", "kind"))
	}
	contentH := h
	if len(buttons) > 0 && h >= 48 {
		contentH -= 44
		buttonW := (w - 8*float32(len(buttons)-1)) / float32(len(buttons))
		for i, b := range buttons {
			id, label := stateString(b, "", "id"), stateString(b, "", "label")
			enabled := b["enabled"] == true && (a.Connected || a.onCommand != nil)
			variant := 1
			if i == 0 {
				variant = 0
			}
			Button60(c, &t, "plugin-blk-"+pluginID+"-"+id, x+float32(i)*(buttonW+8), y+contentH+8, buttonW, 36, label, "", variant, enabled, func() {
				a.command("pluginActionInvoke", map[string]any{"pluginId": pluginID, "surface": "overview", "actionId": id})
			}).Label("插件按钮 " + pluginID + " " + id)
		}
	}
	scale := min(float32(1), contentH/max(float32(1), total))
	for _, v := range blocks {
		b, _ := v.(map[string]any)
		kind := stateString(b, "", "kind")
		if kind == "button" {
			continue
		}
		hh := blockHeight(kind)
		switch kind {
		case "divider":
			rule60(c, &t, x, y+5*scale, w)
		case "progress":
			label60(c, stateString(b, "", "label"), x, y, max(float32(9), 11*scale), t.secondary, 400, w)
			value, _ := stateFloat(b, "value")
			progressLine(c, &a.Palette, x, y+25*scale, w, value)
		default:
			font := float32(13)
			weight := 400
			if kind == "metric" {
				font = 26
				weight = 600
			}
			label60(c, stateString(b, "—", "text"), x, y, max(float32(9), font*scale), t.text, weight, w)
			if kind == "metric" {
				label60(c, stateString(b, "", "label"), x, y+34*scale, max(float32(9), 11*scale), t.secondary, 400, w)
			}
		}
		y += hh * scale
	}
}

func pluginChoice(value bool, yes, no string) string {
	if value {
		return yes
	}
	return no
}
