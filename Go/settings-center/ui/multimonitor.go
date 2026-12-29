package ui

import (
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
		// 勾选任意副屏开关时自动开启「副屏灵动岛」总开关，消除配置无效的困惑。
		next.Enabled = true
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

	cursor := couiCategory60(t, "多显示器与副屏灵动岛", x, y, w)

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

	// 1. 总开关 + 识别屏幕按钮
	heading60("副屏灵动岛", x+20, cursor+16, 15, t.text, w-230)
	label60("支持在指定副屏镜像、仅主屏弹窗或随当前活动屏幕智能路由显示", x+20, cursor+40, 12, t.secondary, 400, w-230).Style(s.Overflow(s.Clip))
	Button60(t, "mm-identify-monitors", x+w-174, cursor+20, 98, 30, "识别屏幕", "", ButtonKindSecondary, canWrite, func() {
		a.command("identifyMonitors", map[string]any{})
		a.pushToast("已在各显示器顶部显示屏幕编号（2 秒后自动隐藏）")
	})
	// TODO(mygo 1.0): c.Key is gone: give an element its key with .Key(k), and keyed rows with ui.For
	toggle60(t, x+w-62, cursor+22, cfg.Enabled, func() {
		next := cfg
		next.Enabled = !cfg.Enabled
		a.saveMultiMonitor(next)
	}).Disabled(!canWrite).Label("副屏灵动岛总开关")

	rowY := cursor + headerH
	rule60(t, x+20, rowY, w-40)

	subEnabled := canWrite && cfg.Enabled
	subTitleColor := t.text
	subDetailColor := t.secondary
	if !cfg.Enabled {
		subTitleColor = t.muted
		subDetailColor = t.muted
	}

	// 2. 路由模式分段选择（总开关关闭时明确弱化禁用）
	modeTitle := "多屏消息与展开路由模式"
	if !cfg.Enabled {
		modeTitle = "多屏消息与展开路由模式（开启总开关或勾选下方副屏后生效）"
	}
	label60(modeTitle, x+20, rowY+12, 13, subTitleColor, 600, w-40).Style(s.Overflow(s.Clip))
	modeLabels := []string{"全屏镜像", "仅主屏通知", "跟随活动屏"}
	modeKeys := []string{"Mirror", "PrimaryOnly", "ActiveMonitor"}
	selectedMode := 0
	for i, k := range modeKeys {
		if cfg.RoutingMode == k {
			selectedMode = i
			break
		}
	}
	segmented60(t, modeLabels, x+20, rowY+38, w-40, 34, selectedMode, func(idx int) {
		if !subEnabled || idx < 0 || idx >= len(modeKeys) {
			return
		}
		next := cfg
		next.RoutingMode = modeKeys[idx]
		a.saveMultiMonitor(next)
	})

	rowY += modeH
	rule60(t, x+20, rowY, w-40)

	// 3. 逐屏全屏隐藏（总开关关闭时明确弱化禁用）
	label60("逐屏全屏自动隐藏", x+20, rowY+11, 13, subTitleColor, 600, w-120).Style(s.Overflow(s.Clip))
	label60("仅隐藏正在全屏游戏或全屏视频的那一块屏幕上的灵动岛，不影响其余屏幕", x+20, rowY+31, 12, subDetailColor, 400, w-120).Style(s.Overflow(s.Clip))
	toggle60(t, x+w-62, rowY+15, cfg.PerMonitorFullscreenHide, func() {
		if !subEnabled {
			return
		}
		next := cfg
		next.PerMonitorFullscreenHide = !cfg.PerMonitorFullscreenHide
		a.saveMultiMonitor(next)
	}).Disabled(!subEnabled).Label("逐屏全屏隐藏开关")

	rowY += fsRowH
	rule60(t, x+20, rowY, w-40)

	// 4. 副屏列表
	if len(secondary) == 0 {
		label60("当前仅检测到主显示器，接入扩展副屏后可在此单独启用副屏灵动岛。", x+20, rowY+16, 12, t.secondary, 400, w-40).Style(s.Overflow(s.Clip))
		return cursor + cardH
	}

	listHint := fmt.Sprintf("选择启用副屏（已检测到 %d 块扩展屏）", len(secondary))
	if !cfg.Enabled {
		listHint = fmt.Sprintf("选择启用副屏（已检测到 %d 块扩展屏 · 勾选任意副屏将自动开启总开关）", len(secondary))
	}
	label60(listHint, x+20, rowY+10, 12, subDetailColor, 500, w-40).Style(s.Overflow(s.Clip))
	rowY += 34
	for i, d := range secondary {
		d := d
		if i > 0 {
			rule60(t, x+20, rowY, w-40)
		}
		on := containsDisplayID(cfg.EnabledDisplays, d.id, d.device)
		label60(d.label, x+20, rowY+8, 13, subTitleColor, 600, w-120).Style(s.Overflow(s.Clip))
		statusText := "未启用副屏灵动岛"
		if on && cfg.Enabled {
			statusText = "已启用副屏灵动岛"
		} else if on && !cfg.Enabled {
			statusText = "已勾选（总开关关闭，暂未显示）"
		}
		label60(statusText, x+20, rowY+27, 11.5, subDetailColor, 400, w-120).Style(s.Overflow(s.Clip))
		toggle60(t, x+w-62, rowY+12, on, func() {
			a.saveMultiMonitor(toggleSecondaryDisplay(cfg, d.id, d.device))
		}).Disabled(!canWrite).Label("副屏开关 " + d.label)
		rowY += dispRowH
	}
	return cursor + cardH
}
