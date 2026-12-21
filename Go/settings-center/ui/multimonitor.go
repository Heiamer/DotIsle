package ui

import (
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"sync"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

type physicalDisplayInfo struct {
	id, device, label string
	primary           bool
	dpi               int
}

var (
	pr5LocaleOnce sync.Once
	pr5LocaleZH   map[string]string
	pr5LocaleEN   map[string]string
)

func loadPR5Locales() {
	pr5LocaleOnce.Do(func() {
		candidates := []string{
			filepath.Join("Assets", "Locales"),
			filepath.Join("..", "..", "Assets", "Locales"),
			filepath.Join("..", "..", "..", "Assets", "Locales"),
		}
		if exe, err := os.Executable(); err == nil {
			candidates = append([]string{filepath.Join(filepath.Dir(exe), "Assets", "Locales")}, candidates...)
		}
		for _, dir := range candidates {
			zh, errZh := prefs.LoadLocaleCatalog(filepath.Join(dir, "zh-CN.json"))
			en, errEn := prefs.LoadLocaleCatalog(filepath.Join(dir, "en-US.json"))
			if errZh == nil && errEn == nil {
				pr5LocaleZH = zh
				pr5LocaleEN = en
				return
			}
		}
	})
}

func pr5Text(lang, key, fallback string) string {
	loadPR5Locales()
	catalog := pr5LocaleZH
	if strings.HasPrefix(strings.ToLower(lang), "en") && len(pr5LocaleEN) > 0 {
		catalog = pr5LocaleEN
	}
	if v, ok := catalog[key]; ok && v != "" {
		return v
	}
	return fallback
}

func (a *App) uiLang() string {
	if a == nil {
		return "zh-CN"
	}
	if lang := stateString(a.settings(), "", "Language"); lang != "" {
		return lang
	}
	return "zh-CN"
}

func physicalDisplaysFromState(state map[string]any) []physicalDisplayInfo {
	raw, _ := state["displays"].([]any)
	out := make([]physicalDisplayInfo, 0, len(raw))
	for _, item := range raw {
		d, ok := item.(map[string]any)
		if !ok {
			continue
		}
		id := stateString(d, "", "id")
		label := stateString(d, "", "label")
		if id == "" || label == "" {
			continue
		}
		dpi := 96
		if v, ok := stateFloat(d, "dpi"); ok && v >= 96 {
			dpi = int(v)
		}
		out = append(out, physicalDisplayInfo{
			id:      id,
			device:  stateString(d, "", "device"),
			label:   label,
			primary: stateBool(d, "primary"),
			dpi:     dpi,
		})
	}
	return out
}

func secondaryPhysicalDisplays(all []physicalDisplayInfo, primarySetting string) []physicalDisplayInfo {
	if len(all) <= 1 {
		return nil
	}
	mainID := ""
	if primarySetting != "" {
		for _, d := range all {
			if strings.EqualFold(d.id, primarySetting) || strings.EqualFold(d.device, primarySetting) {
				mainID = d.id
				break
			}
		}
	}
	if mainID == "" {
		for _, d := range all {
			if d.primary {
				mainID = d.id
				break
			}
		}
	}
	if mainID == "" {
		mainID = all[0].id
	}
	out := make([]physicalDisplayInfo, 0, len(all)-1)
	for _, d := range all {
		if !strings.EqualFold(d.id, mainID) {
			out = append(out, d)
		}
	}
	return out
}

func containsDisplayID(list []string, id, device string) bool {
	for _, item := range list {
		if (id != "" && strings.EqualFold(item, id)) || (device != "" && strings.EqualFold(item, device)) {
			return true
		}
	}
	return false
}

func toggleSecondaryDisplay(cfg prefs.MultiMonitorSettings, displayID string) prefs.MultiMonitorSettings {
	next := prefs.SanitizeMultiMonitor(cfg)
	filtered := make([]string, 0, len(next.EnabledDisplays)+1)
	removed := false
	for _, existing := range next.EnabledDisplays {
		if strings.EqualFold(existing, displayID) {
			removed = true
			continue
		}
		filtered = append(filtered, existing)
	}
	if !removed && strings.TrimSpace(displayID) != "" {
		filtered = append(filtered, displayID)
	}
	next.EnabledDisplays = filtered
	return prefs.SanitizeMultiMonitor(next)
}

func multiMonitorPayload(cfg prefs.MultiMonitorSettings) map[string]any {
	clean := prefs.SanitizeMultiMonitor(cfg)
	displays := make([]any, 0, len(clean.EnabledDisplays))
	for _, id := range clean.EnabledDisplays {
		displays = append(displays, id)
	}
	return map[string]any{
		"enabled":                  clean.Enabled,
		"routingMode":              clean.RoutingMode,
		"perMonitorFullscreenHide": clean.PerMonitorFullscreenHide,
		"enabledDisplays":          displays,
	}
}

func (a *App) pushMultiMonitor(cfg prefs.MultiMonitorSettings) {
	a.pushNative("MultiMonitor", multiMonitorPayload(cfg))
}

func (a *App) islandMultiMonitor60(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	lang := a.uiLang()
	cfg := prefs.ParseMultiMonitorFromMap(a.settings())
	allDisplays := physicalDisplaysFromState(a.State)
	secondary := secondaryPhysicalDisplays(allDisplays, a.islandString("Display", ""))

	headerH := float32(68)
	controlsH := float32(108)
	listHeaderH := float32(34)
	rowH := float32(48)
	listH := rowH
	if len(secondary) > 0 {
		listH = rowH * float32(len(secondary))
	}
	totalH := headerH + controlsH + listHeaderH + listH + 18
	card60(c, t, x, y, w, totalH, themes.RadiusCard60)

	heading60(c, pr5Text(lang, "multimonitor.title", "多显示器独立灵动岛"), x+22, y+16, 15, t.text, w-120)
	label60(c, pr5Text(lang, "multimonitor.subtitle", "为物理副屏启用独立灵动岛与逐屏全屏自动隐藏，未启用的副屏绝不创建空白窗口"), x+22, y+40, 12, t.secondary, 400, w-120)
	toggle60(c, t, x+w-70, y+22, cfg.Enabled, func() {
		next := cfg
		next.Enabled = !cfg.Enabled
		a.pushMultiMonitor(next)
	}).Label(pr5Text(lang, "multimonitor.enabled", "启用多屏独立灵动岛"))

	curY := y + headerH
	rule60(c, t, x+22, curY, w-44)

	routingModes := []string{prefs.RoutingMirror, prefs.RoutingPrimaryOnly, prefs.RoutingActiveMonitor}
	routingLabels := []string{
		pr5Text(lang, "multimonitor.routing.mirror", "多屏同步"),
		pr5Text(lang, "multimonitor.routing.primary_only", "仅主屏交互"),
		pr5Text(lang, "multimonitor.routing.active_monitor", "跟随焦点屏"),
	}
	selectedIdx := 0
	for i, m := range routingModes {
		if m == cfg.RoutingMode {
			selectedIdx = i
			break
		}
	}
	label60(c, pr5Text(lang, "multimonitor.routing.label", "消息与状态路由"), x+22, curY+18, 13, t.text, 500, 180)
	segmented60(c, t, routingLabels, x+w-22-270, curY+11, 270, 32, selectedIdx, func(idx int) {
		if idx >= 0 && idx < len(routingModes) {
			next := cfg
			next.RoutingMode = routingModes[idx]
			a.pushMultiMonitor(next)
		}
	})

	curY += 54
	rule60(c, t, x+22, curY, w-44)
	label60(c, pr5Text(lang, "multimonitor.fullscreen_isolation", "逐屏独立全屏隐藏"), x+22, curY+10, 13, t.text, 500, w-120)
	label60(c, pr5Text(lang, "multimonitor.fullscreen_isolation_hint", "某屏全屏时仅隐藏该屏灵动岛，不影响其他屏幕"), x+22, curY+30, 11, t.secondary, 400, w-120)
	toggle60(c, t, x+w-70, curY+16, cfg.PerMonitorFullscreenHide, func() {
		next := cfg
		next.PerMonitorFullscreenHide = !cfg.PerMonitorFullscreenHide
		a.pushMultiMonitor(next)
	}).Label(pr5Text(lang, "multimonitor.fullscreen_isolation", "逐屏独立全屏隐藏"))

	curY += 54
	rule60(c, t, x+22, curY, w-44)
	label60(c, pr5Text(lang, "multimonitor.secondary_list", "可启用的物理副屏"), x+22, curY+12, 12, t.secondary, 500, w-44)
	curY += listHeaderH

	if len(secondary) == 0 {
		label60(c, pr5Text(lang, "multimonitor.single_monitor_empty", "当前仅检测到 1 台物理显示器，接入副屏后可单独启用"), x+22, curY+12, 12, t.muted, 400, w-44)
		return y + totalH
	}

	dpiLabel := pr5Text(lang, "multimonitor.dpi_label", "缩放")
	for i, d := range secondary {
		d := d
		rowY := curY + float32(i)*rowH
		if i > 0 {
			rule60(c, t, x+22, rowY, w-44)
		}
		on := containsDisplayID(cfg.EnabledDisplays, d.id, d.device)
		scalePct := (d.dpi * 100) / 96
		detail := fmt.Sprintf("%s · %s %d%%", d.label, dpiLabel, scalePct)
		label60(c, detail, x+22, rowY+14, 13, t.text, 500, w-130)
		toggle60(c, t, x+w-70, rowY+12, on, func() {
			a.pushMultiMonitor(toggleSecondaryDisplay(cfg, d.id))
		}).Label(d.label)
	}
	return y + totalH
}
