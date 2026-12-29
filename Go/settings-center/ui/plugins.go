package ui

import (
	"dotisle/settings/i18n"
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
	if a.Shell60 {
		a.loadCenterLayout()
		cards := a.layout.OverviewCards
		if cards == nil {
			cards = defaultCards60
		}
		if containsString(cards, key) {
			a.pushToast(tr(i18n.KeyUiPlugins63b77604))
			return
		}
		a.layout.OverviewCards = append(append([]string{}, cards...), key)
		a.saveCenterLayout60()
		a.pushToast(tr(i18n.KeyUiPluginsFfa4b30b))
		return
	}
	a.loadOverview()
	for _, k := range a.overview.config.Cards {
		if k == key {
			a.pushToast(tr(i18n.KeyUiPlugins63b77604))
			return
		}
	}
	a.overview.config.Cards = append(a.overview.config.Cards, key)
	a.saveOverview()
	a.pushToast(tr(i18n.KeyUiPluginsFfa4b30b))
}
func (a *App) pluginsPage(x, y, w float32) float32 {
	p, s := &a.Palette, &a.Palette.Scheme
	if !a.Shell60 {
		y = a.reminderPluginRows(x, y, w)
	}
	y = a.overviewPluginRow(x, y, w)
	// 新版控制中心中「AI 额度」与「智能邮箱」已有独立专属页面，不再在插件与 API 页重复展示
	if !a.Shell60 {
		y = a.quotaPluginRow(x, y, w)
		y = a.mailPluginRow(x, y, w)
	}
	Label(tr(i18n.KeyUiPluginsEdb0d2cf), x, y, 24, s.OnSurface, true, w-170)
	Button(p, tr(i18n.KeyUiPlugins76a38f0a), x+w-150, y, 150, 38, tr(i18n.KeyUiPlugins0db99aa8), "add", true, a.Connected, func() {
		a.choosePluginFolder()
	})
	Label(tr(i18n.KeyUiPluginsD46387b7), x, y+44, 12, s.OnSurfaceVariant, false, w)
	Label(tr(i18n.KeyUiPlugins7fb46f84), x, y+68, 11, s.OnSurfaceVariant, false, w)
	y += 112
	if err := stateString(a.State, "", "pluginError"); err != "" {
		Label(err, x, y, 12, s.Error, false, w)
		y += 40
	}
	entries := a.plugins()
	if len(entries) == 0 {
		appleWidgetSurface(p, overviewRect{"", x, y, w, 176})
		Label(tr(i18n.KeyUiPluginsD5f702e4), x+24, y+30, 20, s.OnSurface, true, w-48)
		Label(tr(i18n.KeyUiPluginsB735c570), x+24, y+76, 12, s.OnSurfaceVariant, false, w-48)
		Label(tr(i18n.KeyUiPluginsAa7c24e6), x+24, y+106, 12, s.OnSurfaceVariant, false, w-48)
		return y + 200
	}
	for _, entry := range entries {
		id := stateString(entry, "", "id")
		name := stateString(entry, id, "name")
		enabled := entry["enabled"] == true
		err := stateString(entry, "", "error")
		if y+194 < a.scrollY() || y > a.scrollY()+float32(clipH) {
			y += 214
			continue
		}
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
		Button(p, tr(i18n.KeyUiPluginsDd369dba)+id, x+w-208, y+18, 86, 34, pluginChoice(enabled, tr(i18n.KeyUiPagesLeavesD989e551), tr(i18n.KeyUiModulesHubD4e9ca3d)), "", false, a.Connected, func() { a.command("pluginEnable", map[string]any{"id": id, "enabled": !enabled}) })
		Button(p, tr(i18n.KeyUiExtensionPlugins17cb4b77)+id, x+w-110, y+18, 86, 34, tr(i18n.KeyUiCalendarSync2f752c00), "delete", false, a.Connected, func() { a.command("pluginRemove", map[string]any{"id": id}) })
		bx := x + 22
		if len(pluginBlocks(entry, "island")) > 0 {
			Label(pluginChoice(enabled, tr(i18n.KeyUiPlugins8a55a83a), tr(i18n.KeyUiPlugins98937c72)), bx, y+136, 12, s.Primary, false, 170)
			bx += 174
		}
		if a.extensionEnabled(PageWidgets) && len(pluginBlocks(entry, "overview")) > 0 {
			Button(p, tr(i18n.KeyUiPluginsD67b1bed)+id, bx, y+124, 136, 38, tr(i18n.KeyUiPlugins577dddbc), "add", false, enabled && err == "", func() { a.addPluginCard(id) })
			bx += 148
		}
		if a.extensionEnabled(PageWidgets) && len(pluginBlocks(entry, "desktop")) > 0 {
			Button(p, tr(i18n.KeyUiPluginsA5c47c07)+id, bx, y+124, 136, 38, tr(i18n.KeyUiDesktopApple89c47809), "add", false, a.Connected && enabled && err == "" && a.widgetCount() < 16, func() {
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

func (a *App) hydrationPlanRows(p *Palette, x, y, w float32, value map[string]any, available bool) {
	s := &p.Scheme
	goal, serving := &a.reminderFields[2], &a.reminderFields[3]
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i, item := range []struct {
		key, label string
		draft      *leafEditField
	}{{"goalMl", tr(i18n.KeyUiPlugins4253b481), goal}, {"servingMl", tr(i18n.KeyUiPluginsA211d71a), serving}} {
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
		Label(item.label, left, y+134, 12, s.OnSurfaceVariant, false, fieldWidth)
		draft := item.draft
		textSig := ui.NewSignal(draft.text)
		ui.Effect(func() { draft.text = textSig.Get() })
		input := ui.TextInput(textSig).
			MaxLength(5).Style(style.Position(style.Absolute), style.Left(left), style.Top(y+156), style.Width(fieldWidth), style.Height(40), style.FontSize(14), style.TextColor(Col(s.OnSurface))).Label(item.label)
		fieldStyle(&input, p)
		if !available {
			input.Disabled(true)
		}
	}
	g, per, valid := hydrationAmounts(goal.text, serving.text)
	changed := strconv.Itoa(g) != goal.lastNative || strconv.Itoa(per) != serving.lastNative
	fieldWidth := min(float32(156), (w-155)/2)
	Button(p, tr(i18n.KeyUiPlugins55b59a4e), x+58+2*fieldWidth, y+156, 84, 40, tr(i18n.KeyUiPlugins9e77acc7), "", true, available && valid && changed, func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "goalMl": g, "servingMl": per})
	})
	stats, _ := a.State["hydrationToday"].(map[string]any)
	drank, _ := stateFloat(stats, "drankMl")
	storedGoal, goalKnown := stateFloat(value, "goalMl")
	storedServing, servingKnown := stateFloat(value, "servingMl")
	progress := tr(i18n.KeyUiPluginsBa890d09)
	if available && goalKnown {
		progress = tr(i18n.KeyUiPlugins19e0cbcb) + strconv.Itoa(int(drank)) + " / " + strconv.Itoa(int(storedGoal)) + " mL"
		if drank >= storedGoal {
			progress += tr(i18n.KeyUiPluginsBb4a8db8)
		}
	}
	Label(progress, x+22, y+220, 13, s.OnSurface, true, w-188)
	text := tr(i18n.KeyUiPlugins020dfd51)
	if servingKnown {
		text = tr(i18n.KeyUiPluginsC844d0e6) + strconv.Itoa(int(storedServing)) + " mL"
	}
	Button(p, tr(i18n.KeyUiPlugins8bfb88b0), x+w-154, y+208, 132, 36, text, "", true, available && servingKnown, func() {
		a.command("hydrationRecord", nil)
	})
}

func (a *App) reminderPluginRows(x, y, w float32) float32 {
	p, s := &a.Palette, &a.Palette.Scheme
	Label(tr(i18n.KeyUiPlugins7ffdd176), x, y, 24, s.OnSurface, true, w)
	y += 48
	values, _ := a.State["reminderPlugins"].(map[string]any)
	for i, plugin := range [...]struct{ id, name, detail string }{
		{"sedentary", tr(i18n.KeyUiExtensionManagement1733f2c2), tr(i18n.KeyUiPlugins621269f2)},
		{"hydration", tr(i18n.KeyUiExtensionManagementCd2ff969), tr(i18n.KeyUiPlugins7413cbee)},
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
		appleWidgetSurface(p, overviewRect{"", x, y, w, height})
		Label(plugin.name, x+22, y+17, 18, s.OnSurface, true, w-151)
		Label(plugin.detail, x+22, y+47, 12, s.OnSurfaceVariant, false, w-44)
		on := value["enabled"] == true
		toggle := pluginChoice(on, tr(i18n.KeyUiPagesLeavesD989e551), tr(i18n.KeyUiModulesHubD4e9ca3d))
		Button(p, toggle+plugin.name, x+w-102, y+14, 80, 34, toggle, "", on, available && (on || configured != ""), func() {
			a.command("reminderPluginConfigure", map[string]any{"id": plugin.id, "enabled": !on})
		})
		fieldWidth := min(float32(156), w-175)
		textSig := ui.NewSignal(f.text)
		ui.Effect(func() { f.text = textSig.Get() })
		ti := ui.TextInput(textSig).Placeholder(tr(i18n.KeyUiPluginsF3ff1607))
		input := ti.Style(style.Position(style.Absolute), style.Left(x+22), style.Top(y+78), style.Width(fieldWidth), style.Height(40), style.FontSize(14), style.TextColor(Col(s.OnSurface))).Label(plugin.name + tr(i18n.KeyUiPluginsFcb707ad))
		fieldStyle(&input, p)
		if !available {
			input.Disabled(true)
		}
		v, valid := reminderMinutes(f.text)
		canSave := available && valid && strconv.Itoa(v) != configured
		save := func() {
			a.command("reminderPluginConfigure", map[string]any{"id": plugin.id, "minutes": v})
		}
		ti.OnSubmit(func() {
			if curV, curValid := reminderMinutes(f.text); available && curValid && strconv.Itoa(curV) != configured {
				a.command("reminderPluginConfigure", map[string]any{"id": plugin.id, "minutes": curV})
			}
		})
		Label(tr(i18n.KeyUiPlugins28bf227b), x+30+fieldWidth, y+90, 12, s.OnSurfaceVariant, false, 32)
		Button(p, tr(i18n.KeyUiCalendarSyncFadf24db)+plugin.name+tr(i18n.KeyUiPlugins940c8865), x+70+fieldWidth, y+78, 76, 40, tr(i18n.KeyUiCalendarSyncFadf24db), "", true, canSave, save)
		if plugin.id == "hydration" {
			a.hydrationPlanRows(p, x, y, w, value, available)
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
		// TODO(mygo 1.0): a ui.ScrollState is made with ui.NewScrollState() and bound with .TrackScroll(state); read its X(), Y(), MaxX() and MaxY(), and scroll with state.ScrollTo(x, y) (math.MaxFloat32 is the end)
		a.Scroll[PageHome] = ui.ScrollState{}
	}
	a.saveOverview()
}

func (a *App) overviewPluginRow(x, y, w float32) float32 {
	// 滚动视图已按产品决策彻底移除
	_, _ = x, w
	return y
}
func (a *App) pluginCard(r overviewRect) {
	id := strings.TrimPrefix(r.key, "plugin:")
	p := a.pluginByID(id)
	s := &a.Palette.Scheme
	title := stateString(p, id, "name")
	a.cardHeader(r, title)
	IconButton(&a.Palette, tr(i18n.KeyUiPluginsCa0feb71)+id, r.x+r.w-50, r.y+10, 32, 32, "more_horiz", false, true, func() { a.navigate(PagePlugins) })
	if p["enabled"] != true || stateString(p, "", "error") != "" {
		Label(tr(i18n.KeyUiPluginsB320f6b4), r.x+20, r.y+80, 13, s.OnSurfaceVariant, false, r.w-40)
		return
	}
	a.drawPluginBlocks(id, pluginBlocks(p, "overview"), r.x+20, r.y+58, r.w-40, r.h-74)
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
			Button(&a.Palette, tr(i18n.KeyUiPlugins128be5ae)+pluginID+" "+id, x+float32(i)*(buttonW+8), y+contentH+8, buttonW, 36, label, "", i == 0, enabled, func() {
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
