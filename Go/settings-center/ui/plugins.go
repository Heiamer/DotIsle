package ui

import (
	"dotisle/settings/prefs"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"strconv"
	"strings"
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
	if containsString(cards, key) {
		a.pushToast("已经添加到「专注与待办」")
		return
	}
	a.layout.OverviewCards = append(append([]string{}, cards...), key)
	a.saveCenterLayout60()
	a.pushToast("已添加到「专注与待办」页底部")
}
func (a *App) pluginsPage(x, y, w float32) float32 {
	p, s := &a.Palette, &a.Palette.Scheme
	Label("插件积木", x, y, 24, s.OnSurface, true, w-170)
	Button(p, "安装插件", x+w-150, y, 150, 38, "添加本地插件", "add", true, a.Connected, func() {
		a.choosePluginFolder()
	})
	Label("将自己的内容放到灵动岛、概览和桌面。", x, y+44, 12, s.OnSurfaceVariant, false, w)
	Label("选择插件文件夹即可连接；修改清单与数据后自动刷新。", x, y+68, 11, s.OnSurfaceVariant, false, w)
	y += 112
	if err := stateString(a.State, "", "pluginError"); err != "" {
		Label(err, x, y, 12, s.Error, false, w)
		y += 40
	}
	entries := a.plugins()
	if len(entries) == 0 {
		appleWidgetSurface(p, overviewRect{"", x, y, w, 176})
		Label("从第一块积木开始", x+24, y+30, 20, s.OnSurface, true, w-48)
		Label("开发文档：docs/PLUGIN-DEVELOPMENT.md", x+24, y+76, 12, s.OnSurfaceVariant, false, w-48)
		Label("内附示例：examples/plugins/hello", x+24, y+106, 12, s.OnSurfaceVariant, false, w-48)
		return y + 200
	}
	for _, entry := range entries {
		id := stateString(entry, "", "id")
		name := stateString(entry, id, "name")
		enabled := entry["enabled"] == true
		err := stateString(entry, "", "error")
		appleWidgetSurface(p, overviewRect{"", x, y, w, 194})
		Label(name, x+22, y+20, 18, s.OnSurface, true, w-250)
		Label(id+" · "+stateString(entry, "", "version"), x+22, y+50, 11, s.OnSurfaceVariant, false, w-250)
		detail := stateString(entry, "", "description")
		color := s.OnSurfaceVariant
		if err != "" {
			detail = err
			color = s.Error
		}
		Label(detail, x+22, y+82, 12, color, false, w-44)
		Button(p, "启停插件 "+id, x+w-208, y+18, 86, 34, pluginChoice(enabled, "停用", "启用"), "", false, a.Connected, func() { a.command("pluginEnable", map[string]any{"id": id, "enabled": !enabled}) })
		Button(p, "移除插件 "+id, x+w-110, y+18, 86, 34, "移除", "delete", false, a.Connected, func() { a.command("pluginRemove", map[string]any{"id": id}) })
		bx := x + 22
		if len(pluginBlocks(entry, "island")) > 0 {
			Label(pluginChoice(enabled, "灵动岛 · 已接入", "灵动岛 · 已停用"), bx, y+136, 12, s.Primary, false, 170)
			bx += 174
		}
		if a.extensionEnabled(PageWidgets) && len(pluginBlocks(entry, "overview")) > 0 {
			Button(p, "添加插件到概览 "+id, bx, y+124, 136, 38, "添加到概览", "add", false, enabled && err == "", func() { a.addPluginCard(id) })
			bx += 148
		}
		if a.extensionEnabled(PageWidgets) && len(pluginBlocks(entry, "desktop")) > 0 {
			Button(p, "添加插件到桌面 "+id, bx, y+124, 136, 38, "添加到桌面", "add", false, a.Connected && enabled && err == "" && a.widgetCount() < 16, func() {
				a.command("widgetAdd", map[string]any{"kind": "plugin", "size": "large", "config": map[string]any{"pluginId": id, "title": name}})
			})
		}
		y += 214
	}
	return y + 12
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

func (a *App) pluginCard60(t *tokens60, key string, x, y, w, h float32) {
	id := strings.TrimPrefix(key, "plugin:")
	p := a.pluginByID(id)
	title := stateString(p, id, "name")
	card60(t, x, y, w, h, 16)
	label60(title, x+20, y+16, 15, t.text, 600, w-96)
	if p["enabled"] != true || stateString(p, "", "error") != "" {
		label60("插件未启用或已移除", x+20, y+68, 13, t.secondary, 400, w-40)
		return
	}
	a.drawPluginBlocks(id, pluginBlocks(p, "overview"), x+20, y+52, w-40, h-68)
}
func (a *App) drawPluginBlocks(pluginID string, blocks []any, x, y, w, h float32) {
	s := &a.Palette.Scheme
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
			Button(&a.Palette, "插件按钮 "+pluginID+" "+id, x+float32(i)*(buttonW+8), y+contentH+8, buttonW, 36, label, "", i == 0, enabled, func() {
				a.command("pluginActionInvoke", map[string]any{"pluginId": pluginID, "surface": "overview", "actionId": id})
			})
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
		// TODO(mygo 1.0): this switch runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		switch kind {
		case "divider":
			// TODO(mygo 1.0): .Top(y + 5*scale) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y+5*scale), style.Width(w), style.Height(1), style.Background(Col(s.High))).IgnoreInput(true)
		case "progress":
			Label(stateString(b, "", "label"), x, y, max(float32(9), 11*scale), s.OnSurfaceVariant, false, w)
			value, _ := stateFloat(b, "value")
			progressLine(&a.Palette, x, y+25*scale, w, value)
		default:
			font := float32(13)
			if kind == "metric" {
				font = 26
			}
			Label(stateString(b, "—", "text"), x, y, max(float32(9), font*scale), s.OnSurface, kind == "metric", w)
			if kind == "metric" {
				Label(stateString(b, "", "label"), x, y+34*scale, max(float32(9), 11*scale), s.OnSurfaceVariant, false, w)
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
