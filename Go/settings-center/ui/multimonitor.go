package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"strings"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
)

type mmDisplayItem struct {
	id      string
	device  string
	label   string
	primary bool
}

func (a *App) multiMonitorConfig() prefs.MultiMonitorSettings {
	raw, _ := a.settings()["MultiMonitor"].(map[string]any)
	return prefs.ParseMultiMonitorFromMap(raw)
}

func (a *App) multiMonitorDisplays() []mmDisplayItem {
	var out []mmDisplayItem
	if a.State == nil {
		return out
	}
	rawList, _ := a.State["displays"].([]any)
	for _, entry := range rawList {
		m, ok := entry.(map[string]any)
		if !ok {
			continue
		}
		id := stateString(m, "", "id")
		device := stateString(m, "", "device")
		if id == "" {
			id = device
		}
		if id == "" {
			continue
		}
		label := stateString(m, id, "label")
		primary, _ := m["primary"].(bool)
		out = append(out, mmDisplayItem{id: id, device: device, label: label, primary: primary})
	}
	return out
}

func containsDisplayID(list []string, id, device string) bool {
	for _, entry := range list {
		if id != "" && strings.EqualFold(entry, id) {
			return true
		}
		if device != "" && strings.EqualFold(entry, device) {
			return true
		}
	}
	return false
}

// toggleSecondaryDisplay 对称切换副屏列表：移除时同时按 id 与 device（忽略大小写）剔除，避免存了 device 名时永远关不掉。
func toggleSecondaryDisplay(cfg prefs.MultiMonitorSettings, displayID, device string) prefs.MultiMonitorSettings {
	next := cfg
	currentlyOn := containsDisplayID(cfg.EnabledDisplays, displayID, device)
	filtered := make([]string, 0, len(cfg.EnabledDisplays)+1)
	for _, entry := range cfg.EnabledDisplays {
		if (displayID != "" && strings.EqualFold(entry, displayID)) ||
			(device != "" && strings.EqualFold(entry, device)) {
			continue
		}
		filtered = append(filtered, entry)
	}
	if !currentlyOn && displayID != "" {
		filtered = append(filtered, displayID)
	}
	next.EnabledDisplays = filtered
	return prefs.SanitizeMultiMonitor(next)
}

func (a *App) saveMultiMonitor(cfg prefs.MultiMonitorSettings) {
	clean := prefs.SanitizeMultiMonitor(cfg)
	a.pushNative("MultiMonitor", map[string]any{
		"enabled":                  clean.Enabled,
		"routingMode":              clean.RoutingMode,
		"perMonitorFullscreenHide": clean.PerMonitorFullscreenHide,
		"enabledDisplays":          clean.EnabledDisplays,
	})
}

// islandMultiMonitor60 在 COUI 17 灵动岛工作台渲染多显示器管理与副屏灵动岛设置卡片。
func (a *App) islandMultiMonitor60(t *tokens60, x, y, w float32) float32 {
	cfg := a.multiMonitorConfig()
	displays := a.multiMonitorDisplays()
	canWrite := a.Connected || a.onCommand != nil

	var secondary []mmDisplayItem
	for _, d := range displays {
		if !d.primary {
			secondary = append(secondary, d)
		}
	}

	cursor := couiCategory60(t, tr(i18n.KeyUiCoui2074ff7881), x, y, w)

	const headerH = float32(72)
	const modeH = float32(82)
	const fsRowH = float32(58)
	const dispRowH = float32(52)
	extraH := float32(48)
	if len(secondary) > 0 {
		extraH = float32(34) + float32(len(secondary))*dispRowH
	}
	cardH := headerH + modeH + fsRowH + extraH + 10
	card60(t, x, cursor, w, cardH, themes.RadiusCard60)

	// 1. 总开关
	heading60(tr(i18n.KeyUiMultimonitorE0555e3a), x+20, cursor+16, 15, t.text, w-120)
	label60(tr(i18n.KeyUiMultimonitorD1d4a31e), x+20, cursor+40, 12, t.secondary, 400, w-120).Style(s.Overflow(s.Clip))
	// TODO(mygo 1.0): c.Key is gone: give an element its key with .Key(k), and keyed rows with ui.For
	toggle60(t, x+w-62, cursor+22, cfg.Enabled, func() {
		next := cfg
		next.Enabled = !cfg.Enabled
		a.saveMultiMonitor(next)
	}).Disabled(!canWrite).Label(tr(i18n.KeyUiMultimonitor76f92e64))

	rowY := cursor + headerH
	rule60(t, x+20, rowY, w-40)

	// 2. 路由模式分段选择
	label60(tr(i18n.KeyUiMultimonitorDa84f167), x+20, rowY+12, 13, t.text, 600, w-40).Style(s.Overflow(s.Clip))
	modeLabels := []string{tr(i18n.KeyUiMultimonitor6ad64640), tr(i18n.KeyUiMultimonitorE1b1b945), tr(i18n.KeyUiMultimonitorBa47bc14)}
	modeKeys := []string{"Mirror", "PrimaryOnly", "ActiveMonitor"}
	selectedMode := 0
	for i, k := range modeKeys {
		if cfg.RoutingMode == k {
			selectedMode = i
			break
		}
	}
	segmented60(t, modeLabels, x+20, rowY+38, w-40, 34, selectedMode, func(idx int) {
		if !canWrite || idx < 0 || idx >= len(modeKeys) {
			return
		}
		next := cfg
		next.RoutingMode = modeKeys[idx]
		a.saveMultiMonitor(next)
	})

	rowY += modeH
	rule60(t, x+20, rowY, w-40)

	// 3. 逐屏全屏隐藏
	label60(tr(i18n.KeyUiMultimonitor481a37c5), x+20, rowY+11, 13, t.text, 600, w-120).Style(s.Overflow(s.Clip))
	label60(tr(i18n.KeyUiMultimonitor6eedcc91), x+20, rowY+31, 12, t.secondary, 400, w-120).Style(s.Overflow(s.Clip))
	toggle60(t, x+w-62, rowY+15, cfg.PerMonitorFullscreenHide, func() {
		next := cfg
		next.PerMonitorFullscreenHide = !cfg.PerMonitorFullscreenHide
		a.saveMultiMonitor(next)
	}).Disabled(!canWrite).Label(tr(i18n.KeyUiMultimonitorFdd5e36c))

	rowY += fsRowH
	rule60(t, x+20, rowY, w-40)

	// 4. 副屏列表
	if len(secondary) == 0 {
		label60(tr(i18n.KeyUiMultimonitorDcb36653), x+20, rowY+16, 12, t.secondary, 400, w-40).Style(s.Overflow(s.Clip))
		return cursor + cardH
	}

	label60(fmt.Sprintf(tr(i18n.KeyUiMultimonitorE56d8402), len(secondary)), x+20, rowY+10, 12, t.secondary, 500, w-40).Style(s.Overflow(s.Clip))
	rowY += 34
	for i, d := range secondary {
		d := d
		if i > 0 {
			rule60(t, x+20, rowY, w-40)
		}
		on := containsDisplayID(cfg.EnabledDisplays, d.id, d.device)
		label60(d.label, x+20, rowY+8, 13, t.text, 600, w-120).Style(s.Overflow(s.Clip))
		statusText := tr(i18n.KeyUiMultimonitor07c38f56)
		if on {
			statusText = tr(i18n.KeyUiMultimonitor25fecec5)
		}
		label60(statusText, x+20, rowY+27, 11.5, t.secondary, 400, w-120).Style(s.Overflow(s.Clip))
		toggle60(t, x+w-62, rowY+12, on, func() {
			a.saveMultiMonitor(toggleSecondaryDisplay(cfg, d.id, d.device))
		}).Disabled(!canWrite).Label(tr(i18n.KeyUiMultimonitor9cdfe25b) + d.label)
		rowY += dispRowH
	}
	return cursor + cardH
}
