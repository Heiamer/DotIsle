package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"strconv"
	"strings"
	"time"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type quotaFields struct {
	five, week, savedFive, savedWeek string
	row, metric                      int
}

func quotaPercent(value string) (int, bool) {
	value = strings.TrimSpace(value)
	for _, c := range value {
		if c < '0' || c > '9' {
			return 0, false
		}
	}
	n, err := strconv.Atoi(value)
	return n, err == nil && n >= 0 && n <= 100
}

func quotaFormat(row map[string]any, key string) string {
	if v, ok := stateFloat(row, key); ok && 0 <= v && v <= 100 {
		return fmt.Sprintf("%.0f%%", v)
	}
	return "—"
}

func quotaRow(state map[string]any, index int) (map[string]any, int, int) {
	rows, _ := state["readings"].([]any)
	if len(rows) == 0 {
		return nil, 0, 0
	}
	index = min(max(index, 0), len(rows)-1)
	row, _ := rows[index].(map[string]any)
	return row, index, len(rows)
}

func quotaStatus(state, settings map[string]any) string {
	if state["nativeSources"] != true {
		return tr(i18n.KeyUiQuotaPlugins59de4866)
	}
	if settings["enabled"] != true {
		return tr(i18n.KeyUiQuotaPlugins9e72ef7b)
	}
	if state["pending"] == true {
		return tr(i18n.KeyUiAboutNeoswissFcabadb2)
	}
	status := stateString(state, "", "status")
	if status != "" && status != tr(i18n.KeyUiAboutNeoswissB796f2d4) {
		return status
	}
	return tr(i18n.KeyUiQuotaPluginsB44dbffe)
}

func (a *App) quotaPluginRow(x, y, w float32) float32 {
	state, supported := a.State["aiQuota"].(map[string]any)
	type quotaToggleOption struct{ key, title string }
	localCaps := quotaLocalToggleList(state)
	toggleOptions := make([]quotaToggleOption, 0, len(localCaps)+1)
	for _, cap := range localCaps {
		if cap.LocalSettingKey == "" {
			continue
		}
		title := cap.Name + tr(i18n.KeyUiQuotaPluginsE32f2699)
		if cap.LocalSettingKey == "antigravity" {
			title = tr(i18n.KeyUiQuotaPlugins08e01f55)
		}
		toggleOptions = append(toggleOptions, quotaToggleOption{key: cap.LocalSettingKey, title: title})
	}
	toggleOptions = append(toggleOptions, quotaToggleOption{key: "codexQuestions", title: tr(i18n.KeyUiQuotaPluginsCba67d7b)})
	extraRows := max(0, (len(toggleOptions)+1)/2-2)
	extraH := float32(extraRows) * 41
	height := float32(583) + extraH
	if y+height < a.scrollY() || y > a.scrollY()+float32(clipH) {
		return y + height + 12
	}
	p, s := &a.Palette, &a.Palette.Scheme
	settings, _ := state["settings"].(map[string]any)
	five, week := 20, 10
	if n, ok := stateFloat(settings, "fiveHour"); ok {
		five = int(n)
	}
	if n, ok := stateFloat(settings, "weekly"); ok {
		week = int(n)
	}
	f := &a.quotaFields
	if value := strconv.Itoa(five); f.savedFive != value {
		f.five, f.savedFive = value, value
	}
	if value := strconv.Itoa(week); f.savedWeek != value {
		f.week, f.savedWeek = value, value
	}
	enabled := settings["enabled"] == true
	available := a.Connected && supported && state["nativeSources"] == true
	currency := "USD"
	if unit, ok := settings["relayCurrency"].(string); ok && (unit == "CNY" || unit == "POINTS") {
		currency = unit
	}
	send := func(on bool, five, week int, unit string, overrides ...string) {
		values := map[string]any{"enabled": on, "fiveHour": five, "weekly": week, "relayCurrency": unit}
		for _, key := range overrides {
			values[key] = settings[key] != true
		}
		a.command("aiQuotaConfigure", values)
	}
	appleWidgetSurface(p, overviewRect{"", x, y, w, height})
	Label(tr(i18n.KeyWidgetQuotaTitle), x+22, y+17, 20, s.OnSurface, true, w-245)
	toggle := pluginChoice(enabled, tr(i18n.KeyUiPagesLeavesD989e551), tr(i18n.KeyUiModulesHubD4e9ca3d))
	Button(p, tr(i18n.KeyUiQuotaPlugins6bbe0af9), x+w-209, y+14, 104, 34, tr(i18n.KeyUiQuotaPlugins6055a922), "", false, available, func() { a.quotaSources.open = true; a.Refresh() })
	Button(p, toggle+tr(i18n.KeyWidgetQuotaMonitorTitle), x+w-94, y+14, 72, 34, toggle, "", enabled, available, func() { send(!enabled, five, week, currency) })
	Label(tr(i18n.KeyUiQuotaPluginsF54f28c5), x+22, y+53, 12, s.OnSurfaceVariant, false, w-44)
	layout := []struct {
		name   string
		value  *string
		offset float32
	}{{tr(i18n.KeyUiQuotaPlugins9cdd39e0), &f.five, 0}, {tr(i18n.KeyUiQuotaPluginsF36421bf), &f.week, 113}}
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for _, field := range layout {
		fx := x + 22 + field.offset
		Label(field.name, fx, y+84, 12, s.OnSurfaceVariant, false, 113)
		valPtr := field.value
		valSig := ui.NewSignal(*valPtr)
		ui.Effect(func() { *valPtr = valSig.Get() })
		input := ui.TextInput(valSig).Style(style.Position(style.Absolute), style.Left(fx), style.Top(y+104), style.Width(100), style.Height(36)).Label(field.name)
		fieldStyle(&input, p)
		input.Disabled(!available)
	}
	fiveNext, fiveOK := quotaPercent(f.five)
	weekNext, weekOK := quotaPercent(f.week)
	Button(p, tr(i18n.KeyUiQuotaPlugins96bca2cb), x+248, y+104, 72, 36, tr(i18n.KeyUiCalendarSyncFadf24db), "", true, available && fiveOK && weekOK && (five != fiveNext || week != weekNext), func() { send(enabled, fiveNext, weekNext, currency) })
	Button(p, tr(i18n.KeyUiQuotaPlugins702bb623), x+w-94, y+104, 72, 36, tr(i18n.KeyUiExtensions2038108eaa), "", true, available && enabled && state["pending"] != true, func() { a.command("aiQuotaRefresh", nil) })
	t := theme60(p)
	choice := func(label string, x, y, w float32, text string, on bool, pick func()) {
		kind := ButtonKindInset
		if on {
			kind = ButtonKindChipOn
		}
		Button60(&t, label, x, y, w, 34, text, "", kind, available, pick).Label(label).AccessSelected(on)
	}
	Label(tr(i18n.KeyUiQuotaPluginsFb6d03f0), x+22, y+161, 13, s.OnSurface, true, 172)
	choice(tr(i18n.KeyUiQuotaPluginsD176a1c4), x+22, y+184, 98, tr(i18n.KeyUiQuotaPlugins8436dd80), currency == "USD", func() {
		if currency != "USD" {
			send(enabled, five, week, "USD")
		}
	})
	choice(tr(i18n.KeyUiQuotaPlugins419c4971), x+129, y+184, 98, tr(i18n.KeyUiQuotaPlugins14f6d196), currency == "CNY", func() {
		if currency != "CNY" {
			send(enabled, five, week, "CNY")
		}
	})
	choice(tr(i18n.KeyUiQuotaPluginsCec41f3d), x+236, y+184, 98, tr(i18n.KeyUiQuotaPlugins8f18ba89), currency == "POINTS", func() {
		if currency != "POINTS" {
			send(enabled, five, week, "POINTS")
		}
	})
	Label(tr(i18n.KeyUiQuotaPlugins482925fb), x+22, y+222, 12, s.OnSurfaceVariant, false, w-44)
	Label(tr(i18n.KeyUiQuotaPluginsC2a4964f), x+22, y+244, 12, s.OnSurfaceVariant, false, w-44)
	gap := float32(8)
	cell := min(float32(186), (w-44-gap)/2)
	for i, option := range toggleOptions {
		on := settings[option.key] == true
		left := x + 22 + float32(i%2)*(cell+gap)
		top := y + 267 + 41*float32(i/2)
		key := option.key
		choice(option.title, left, top, cell, option.title+pluginChoice(on, tr(i18n.KeyUiQuotaPlugins59db8957), tr(i18n.KeyUiQuotaPluginsEfb6db51)), on, func() {
			send(enabled, five, week, currency, key)
		})
	}
	offset := float32(131) + extraH
	y += offset
	row, index, count := quotaRow(state, f.row)
	if row == nil {
		Label(quotaStatus(state, settings), x+22, y+247, 15, s.OnSurface, true, w-44)
		Label(tr(i18n.KeyUiQuotaPlugins9d7bd338), x+22, y+278, 12, s.OnSurfaceVariant, false, w-44)
	} else {
		quotaLogo(p.Dark, x+22, y+240, 26, stateString(row, "", "provider"))
		Label(stateString(row, tr(i18n.KeyUiQuota60B88f10e8), "name"), x+56, y+242, 17, s.OnSurface, true, w-208)
		Label(strings.Trim(strings.Join([]string{stateString(row, "", "status"), stateString(row, "", "plan")}, " · "), " ·"), x+22, y+273, 12, s.OnSurfaceVariant, false, w-44)
		Label(fmt.Sprintf("%d / %d", index+1, count), x+w-139, y+248, 12, s.OnSurfaceVariant, false, 57)
		IconButton(p, tr(i18n.KeyUiQuotaPlugins15587771), x+w-83, y+237, 28, 28, "arrow_back", false, index > 0, func() { f.row = index - 1; f.metric = 0 })
		IconButton(p, tr(i18n.KeyUiQuotaPlugins8b91c5e0), x+w-50, y+237, 28, 28, "arrow_forward", false, index+1 < count, func() { f.row = index + 1; f.metric = 0 })
		metrics := quotaDetailMetrics(row)
		at := min(max(f.metric, 0), max(len(metrics)-1, 0)/3*3)
		for i := at; i < min(at+3, len(metrics)); i++ {
			metric, _ := metrics[i].(map[string]any)
			label := stateString(metric, tr(i18n.KeyUiQuota203fa9a9d3), "label")
			if epoch, ok := stateFloat(metric, "resetAt"); ok {
				label += " · " + time.Unix(int64(epoch), 0).Format("01/02 15:04") + tr(i18n.KeyUiQuota20C5f940ce)
			}
			line := y + 308 + float32(i-at)*31
			Label(label, x+22, line, 12, s.OnSurfaceVariant, false, w*.55-28)
			Label(stateString(metric, "—", "value"), x+w*.56, line, 13, s.OnSurface, true, w*.44-22)
		}
		if len(metrics) == 0 {
			Label(tr(i18n.KeyUiQuotaPlugins31bcf814), x+22, y+311, 12, s.OnSurfaceVariant, false, w-44)
		} else if len(metrics) > 3 {
			IconButton(p, tr(i18n.KeyUiQuotaPlugins1581b509), x+w-83, y+396, 28, 28, "arrow_back", false, at > 0, func() { f.metric = at - 3 })
			IconButton(p, tr(i18n.KeyUiQuotaPlugins4f8ec9eb), x+w-50, y+396, 28, 28, "arrow_forward", false, at+3 < len(metrics), func() { f.metric = at + 3 })
		}
	}
	Button(p, tr(i18n.KeyUiQuotaPlugins6991f2e6), x+22, y+406, 132, 32, tr(i18n.KeyUiPlugins577dddbc), "add", true, true, a.addQuotaOverviewCard)
	return y - offset + height + 12
}

func (a *App) addQuotaOverviewCard() {
	a.loadOverview()
	for _, key := range a.overview.config.Cards {
		if key == "aiQuota" {
			a.pushToast(tr(i18n.KeyUiQuotaPluginsD300c792))
			return
		}
	}
	a.overview.config.Cards = append(a.overview.config.Cards, "aiQuota")
	a.saveOverview()
	a.pushToast(tr(i18n.KeyUiQuotaPlugins7318dde2))
}

func quotaHasWindows(row map[string]any) bool {
	return quotaFormat(row, "fiveHour") != "—" || quotaFormat(row, "weekly") != "—"
}

func quotaTokenMetric(raw any) bool {
	metric, _ := raw.(map[string]any)
	_, ok := metric["tokenQuota"].(map[string]any)
	return ok
}

func quotaDetailMetrics(row map[string]any) []any {
	metrics, _ := row["metrics"].([]any)
	if row["provider"] != "zcode" || !quotaHasWindows(row) {
		return metrics
	}
	visible := make([]any, 0, len(metrics))
	for _, raw := range metrics {
		if !quotaTokenMetric(raw) {
			visible = append(visible, raw)
		}
	}
	return visible
}

func quotaOverviewToken(row map[string]any) string {
	if row["provider"] != "zcode" || quotaHasWindows(row) {
		return ""
	}
	metrics, _ := row["metrics"].([]any)
	for _, raw := range metrics {
		if quotaTokenMetric(raw) {
			metric, _ := raw.(map[string]any)
			return stateString(metric, "", "value")
		}
	}
	return ""
}

func (a *App) dashboardQuota(r overviewRect) {
	p, s := &a.Palette, &a.Palette.Scheme
	a.cardHeader(r, tr(i18n.KeyWidgetQuotaTitle))
	state, _ := a.State["aiQuota"].(map[string]any)
	settings, _ := state["settings"].(map[string]any)
	row, index, count := quotaRow(state, a.quotaFields.row)
	x, y, w := r.x+20, r.y, r.w-40
	if row == nil {
		Label(quotaStatus(state, settings), x, y+62, 15, s.OnSurface, true, w)
		Label(tr(i18n.KeyUiQuotaPlugins08fa374c), x, y+92, 12, s.OnSurfaceVariant, false, w)
	} else {
		quotaLogo(p.Dark, x, y+55, 24, stateString(row, "", "provider"))
		Label(stateString(row, tr(i18n.KeyUiQuota60B88f10e8), "name"), x+32, y+58, 15, s.OnSurface, true, w-107)
		if count > 1 {
			IconButton(p, tr(i18n.KeyUiQuotaPlugins2a171b6d), x+w-64, y+51, 27, 27, "arrow_back", false, index > 0, func() { a.quotaFields.row = index - 1; a.quotaFields.metric = 0 })
			IconButton(p, tr(i18n.KeyUiQuotaPlugins0cc22848), x+w-30, y+51, 27, 27, "arrow_forward", false, index+1 < count, func() { a.quotaFields.row = index + 1; a.quotaFields.metric = 0 })
		}
		Label(stateString(row, tr(i18n.KeyUiQuota60Dfc0ea2e), "status"), x, y+86, 12, s.OnSurfaceVariant, false, w)
		metrics, _ := row["metrics"].([]any)
		if quotaHasWindows(row) {
			for i, m := range []struct{ title, key string }{{tr(i18n.KeyUiQuotaPluginsA14c6ae9), "fiveHour"}, {tr(i18n.KeyUiQuotaPluginsC8668078), "weekly"}} {
				left := x + float32(i)*(w/2+4)
				Label(m.title, left, y+123, 12, s.OnSurfaceVariant, false, w/2-4)
				Label(quotaFormat(row, m.key), left, y+149, 24, s.OnSurface, true, w/2-4)
			}
		} else if token := quotaOverviewToken(row); token != "" {
			Label(tr(i18n.KeyUiQuotaPlugins88e3ab8f), x, y+123, 12, s.OnSurfaceVariant, false, w)
			Label(token, x, y+149, 16, s.OnSurface, true, w)
		} else if row["provider"] == "zcode" {
			Label(tr(i18n.KeyUiQuotaPlugins42440e9d), x, y+123, 12, s.OnSurfaceVariant, false, w)
			Label("—", x, y+149, 21, s.OnSurface, true, w)
		} else if len(metrics) > 0 {
			metric, _ := metrics[0].(map[string]any)
			Label(stateString(metric, tr(i18n.KeyUiQuotaPlugins42440e9d), "label"), x, y+123, 12, s.OnSurfaceVariant, false, w)
			Label(stateString(metric, "—", "value"), x, y+149, 21, s.OnSurface, true, w)
		}
	}
	Button(p, tr(i18n.KeyUiQuotaPluginsA520161c), x, y+r.h-51, min(138, w), 32, tr(i18n.KeyUiQuotaPlugins24d9b288), "", false, true, func() { a.navigate(PagePlugins) })
}
