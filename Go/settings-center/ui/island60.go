// E — DotIsle 1.0 unified Dynamic Island hub. Every island setting lives under
// PageIsland60 across four horizontal sections below a pinned live native
// preview card, committing immediately via pushNative with debounced slider
// updates and one-step undo / reset-to-defaults.
package ui

import (
	"fmt"
	"image"
	"math"
	"slices"
	"strings"
	"time"

	"dotisle/settings/island"
	"dotisle/settings/themes"
	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
)

const (
	islandSectionOverview     = 0
	islandSectionAppearance   = 1
	islandSectionInteraction  = 2
	islandSectionMotion       = 3
	islandSectionMultiMonitor = 4

	islandSliderDebounceDelay = 120 * time.Millisecond
)

var islandSectionNames60 = [5]string{
	"概览与模块",
	"外观与材质",
	"交互与常驻",
	"动效与高级",
	"多屏与暂存",
}

type islandNativeUpdate60 struct {
	key, label string
	value      any
}

type islandUndoEntry60 struct {
	updates []islandNativeUpdate60
	quota   map[string]any
}

// islandNativeState60 holds the live native values read from App.State.
type islandNativeState60 struct {
	hideFullscreen   bool
	cornerRadius     float64
	topGap           float64
	dualSatellite    bool
	devices          bool
	verification     bool
	clipboardEnabled bool
	quotaEnabled     bool
	quotaKnown       bool
	order            []string
}

var defaultIslandModuleOrder60 = []string{"music", "devices", "verification", "focus", "quota", "clipboard"}

var islandModuleLabels60 = map[string][2]string{
	"music":        {"音乐与歌词", "同步系统媒体播放状态与实时滚动歌词"},
	"devices":      {"设备连接与电量", "蓝牙耳机、键鼠连接弹窗与低电量提醒"},
	"verification": {"验证码与消息", "自动识别短信验证码并支持一键复制"},
	"focus":        {"专注与计时", "番茄钟与倒计时卫星岛实时同步"},
	"quota":        {"AI 额度监控", "实时追踪 API 用量与剩余配额状态"},
	"clipboard":    {"剪贴板历史", "记录文本、图片与文件，支持搜索与置顶"},
}

func numeric60(value any) (float64, bool) {
	switch n := value.(type) {
	case float64:
		return n, true
	case float32:
		return float64(n), true
	case int:
		return float64(n), true
	case int64:
		return float64(n), true
	}
	return 0, false
}

func clampRadius60(value float64) float64 {
	if value < 8 {
		return 8
	}
	if value > 48 {
		return 48
	}
	return value
}

func sanitizeModuleOrder60(order []string) []string {
	out := make([]string, 0, len(defaultIslandModuleOrder60))
	seen := map[string]bool{}
	for _, key := range order {
		if _, ok := islandModuleLabels60[key]; ok && !seen[key] {
			out = append(out, key)
			seen[key] = true
		}
	}
	for _, key := range defaultIslandModuleOrder60 {
		if !seen[key] {
			out = append(out, key)
		}
	}
	return out
}

// readIslandNative60 reads the live native island values from the latest snapshot,
// falling back to native defaults when a key is absent.
func (a *App) readIslandNative60() islandNativeState60 {
	native := islandNativeState60{
		hideFullscreen:   true,
		cornerRadius:     38,
		topGap:           3,
		dualSatellite:    true,
		devices:          true,
		verification:     true,
		clipboardEnabled: true,
		quotaEnabled:     false,
		order:            slices.Clone(defaultIslandModuleOrder60),
	}
	settings := a.settings()
	switch raw := settings["IslandModuleOrder"].(type) {
	case []any:
		order := make([]string, 0, len(raw))
		for _, slot := range raw {
			if id, ok := slot.(string); ok {
				order = append(order, id)
			}
		}
		native.order = sanitizeModuleOrder60(order)
	case []string:
		native.order = sanitizeModuleOrder60(raw)
	}
	if gap, ok := numeric60(settings["IslandTopGap"]); ok {
		native.topGap = gap
	}
	if dual, ok := settings["IslandDualSatellite"].(bool); ok {
		native.dualSatellite = dual
	}
	if value, ok := settings["HideIslandWhenFullscreen"].(bool); ok {
		native.hideFullscreen = value
	}
	if motion, ok := settings["Motion"].(map[string]any); ok {
		if value, ok := numeric60(motion["Radius"]); ok {
			native.cornerRadius = clampRadius60(value)
		}
	} else if value, ok := numeric60(settings["MotionRadius"]); ok {
		native.cornerRadius = clampRadius60(value)
	}
	if value, ok := settings["DeviceRemindersEnabled"].(bool); ok {
		native.devices = value
	}
	if value, ok := settings["VerificationCodeEnabled"].(bool); ok {
		native.verification = value
	}
	if value, ok := settings["ClipboardEnabled"].(bool); ok {
		native.clipboardEnabled = value
	}
	if quota, ok := a.State["aiQuota"].(map[string]any); ok {
		if qs, ok := quota["settings"].(map[string]any); ok {
			if value, ok := qs["enabled"].(bool); ok {
				native.quotaEnabled, native.quotaKnown = value, true
			}
		}
	}
	return native
}

// ---------------------------------------------------------------------------
// Instant apply, debounced sliders, one-step undo & reset

func (a *App) ensureSettingsMap60() map[string]any {
	if a.State == nil {
		a.State = map[string]any{}
	}
	s, ok := a.State["settings"].(map[string]any)
	if !ok || s == nil {
		s = map[string]any{}
		a.State["settings"] = s
	}
	return s
}

func (a *App) currentIslandSetting60(key string) any {
	if key == "IslandModuleOrder" {
		return slices.Clone(a.readIslandNative60().order)
	}
	if v := a.islandSetting(key, nil); v != nil {
		return v
	}
	switch key {
	case "IslandTopGap":
		return 3.0
	case "MotionRadius":
		return 38.0
	case "IslandDualSatellite", "HideIslandWhenFullscreen", "DeviceRemindersEnabled", "VerificationCodeEnabled", "ClipboardEnabled":
		return true
	case "IslandSizeMode":
		return "Classic"
	}
	return nil
}

func (a *App) setOptimisticSetting60(key string, value any) {
	s := a.ensureSettingsMap60()
	if rest, ok := strings.CutPrefix(key, "Motion"); ok {
		m, ok := s["Motion"].(map[string]any)
		if !ok || m == nil {
			m = map[string]any{}
			s["Motion"] = m
		}
		m[rest] = value
		return
	}
	if rest, ok := strings.CutPrefix(key, "Spring"); ok {
		m, ok := s["Motion"].(map[string]any)
		if !ok || m == nil {
			m = map[string]any{}
			s["Motion"] = m
		}
		sp, ok := m["Spring"].(map[string]any)
		if !ok || sp == nil {
			sp = map[string]any{}
			m["Spring"] = sp
		}
		sp[rest] = value
		return
	}
	if order, ok := value.([]string); ok {
		s[key] = slices.Clone(order)
		return
	}
	s[key] = value
}

// commitIslandSetting60 records a one-step undo entry, updates optimistic local
// state so the live preview reflects the change immediately, and sends pushNative.
func (a *App) commitIslandSetting60(key string, value any) {
	prev := a.currentIslandSetting60(key)
	if prev != nil {
		a.islandUndo60 = &islandUndoEntry60{
			updates: []islandNativeUpdate60{{key: key, value: prev}},
		}
	}
	a.setOptimisticSetting60(key, value)
	a.pushNative(key, value)
}

// commitIslandSlider60 updates optimistic state immediately for smooth preview
// feedback and debounces pushNative during drag gestures. When immediate is true
// (pointer release), any pending timer is cancelled and pushNative is flushed
// right away, recording the pre-drag baseline as a single undo step.
func (a *App) commitIslandSlider60(key string, value float64, immediate bool) {
	a.islandDebounceMu.Lock()
	if a.islandSliderStart == nil {
		a.islandSliderStart = map[string]any{}
	}
	if _, tracking := a.islandSliderStart[key]; !tracking {
		a.islandSliderStart[key] = a.currentIslandSetting60(key)
	}
	if a.islandSliderTimers == nil {
		a.islandSliderTimers = map[string]*time.Timer{}
	}
	if timer := a.islandSliderTimers[key]; timer != nil {
		timer.Stop()
		delete(a.islandSliderTimers, key)
	}
	if immediate {
		prev := a.islandSliderStart[key]
		delete(a.islandSliderStart, key)
		a.islandDebounceMu.Unlock()
		if prev != nil {
			a.islandUndo60 = &islandUndoEntry60{
				updates: []islandNativeUpdate60{{key: key, value: prev}},
			}
		}
		a.setOptimisticSetting60(key, value)
		a.pushNative(key, value)
		return
	}
	a.setOptimisticSetting60(key, value)
	a.islandSliderTimers[key] = time.AfterFunc(islandSliderDebounceDelay, func() {
		a.islandDebounceMu.Lock()
		delete(a.islandSliderTimers, key)
		a.islandDebounceMu.Unlock()
		if a.onCommand != nil || a.Win == nil {
			a.pushNative(key, value)
			return
		}
		mygo.RunOnMain(func() {
			a.pushNative(key, value)
		})
	})
	a.islandDebounceMu.Unlock()
}

func (a *App) quotaPayload60(enabled bool) (map[string]any, map[string]any, string) {
	quota, ok := a.State["aiQuota"].(map[string]any)
	if !ok {
		return nil, nil, "AI 额度（缺少当前设置快照，未提交）"
	}
	qs, ok := quota["settings"].(map[string]any)
	if !ok {
		return nil, nil, "AI 额度（缺少当前设置快照，未提交）"
	}
	fiveHour, okFive := stateFloat(qs, "fiveHour")
	weekly, okWeekly := stateFloat(qs, "weekly")
	currency := stateString(qs, "", "relayCurrency")
	if !okFive || !okWeekly || currency == "" {
		return nil, nil, "AI 额度（当前设置快照不完整，未提交）"
	}
	prevEnabled, _ := qs["enabled"].(bool)
	prev := map[string]any{
		"enabled":       prevEnabled,
		"fiveHour":      int(fiveHour),
		"weekly":        int(weekly),
		"relayCurrency": currency,
	}
	next := map[string]any{
		"enabled":       enabled,
		"fiveHour":      int(fiveHour),
		"weekly":        int(weekly),
		"relayCurrency": currency,
	}
	return next, prev, ""
}

func (a *App) commitIslandQuota60(enabled bool) {
	next, prev, failure := a.quotaPayload60(enabled)
	if failure != "" {
		a.pushToast(failure)
		return
	}
	a.islandUndo60 = &islandUndoEntry60{quota: prev}
	if quota, ok := a.State["aiQuota"].(map[string]any); ok {
		if qs, ok := quota["settings"].(map[string]any); ok {
			qs["enabled"] = enabled
		}
	}
	a.command("aiQuotaConfigure", next)
}

func (a *App) resetIslandDefaults60() {
	native := a.readIslandNative60()
	prev := []islandNativeUpdate60{
		{key: "IslandTopGap", value: native.topGap},
		{key: "MotionRadius", value: native.cornerRadius},
		{key: "IslandDualSatellite", value: native.dualSatellite},
		{key: "HideIslandWhenFullscreen", value: native.hideFullscreen},
		{key: "DeviceRemindersEnabled", value: native.devices},
		{key: "VerificationCodeEnabled", value: native.verification},
		{key: "ClipboardEnabled", value: native.clipboardEnabled},
		{key: "IslandModuleOrder", value: slices.Clone(native.order)},
	}
	a.islandUndo60 = &islandUndoEntry60{updates: prev}
	defaults := []islandNativeUpdate60{
		{key: "IslandSizeMode", value: "Classic"},
		{key: "IslandTopGap", value: 3.0},
		{key: "MotionRadius", value: 38.0},
		{key: "IslandDualSatellite", value: true},
		{key: "HideIslandWhenFullscreen", value: true},
		{key: "DeviceRemindersEnabled", value: true},
		{key: "VerificationCodeEnabled", value: true},
		{key: "ClipboardEnabled", value: true},
		{key: "IslandModuleOrder", value: slices.Clone(defaultIslandModuleOrder60)},
	}
	for _, u := range defaults {
		a.setOptimisticSetting60(u.key, u.value)
		a.pushNative(u.key, u.value)
	}
	a.pushToast("已重置灵动岛默认设置")
}

func (a *App) undoIsland60() {
	entry := a.islandUndo60
	if entry == nil {
		return
	}
	a.islandUndo60 = nil
	for _, u := range entry.updates {
		a.setOptimisticSetting60(u.key, u.value)
		a.pushNative(u.key, u.value)
	}
	if entry.quota != nil {
		if quota, ok := a.State["aiQuota"].(map[string]any); ok {
			if qs, ok := quota["settings"].(map[string]any); ok {
				if en, ok := entry.quota["enabled"].(bool); ok {
					qs["enabled"] = en
				}
			}
		}
		a.command("aiQuotaConfigure", entry.quota)
	}
	a.pushToast("已撤销上次更改")
}

// ---------------------------------------------------------------------------
// Header & Workspace (pinned preview + 4 section tabs + scrollable body)

func (a *App) islandHeader60(c *ui.Context, t *tokens60, right float32) {
	canAct := a.Connected || a.onCommand != nil
	Button60(c, t, "撤销", right-196, 16, 86, 32, "撤销", "", 1, canAct && a.islandUndo60 != nil, a.undoIsland60)
	Button60(c, t, "重置默认", right-102, 16, 102, 32, "重置默认", "", 1, canAct, a.resetIslandDefaults60)
}

func (a *App) island60Workspace(c *ui.Context, t *tokens60, w, h float32) {
	ts := textScale(c)
	previewH := float32(196)
	tabH := float32(36)
	if ts > 1.01 {
		previewH *= 1 + (ts-1)*0.25
		tabH = max(tabH, LineHeight(13*ts)+14)
	}
	tabTop := previewH + 14
	bodyTop := tabTop + tabH + 14
	a.islandPreviewCard60(c, t, 0, 0, w, previewH)
	a.islandSectionTabs60(c, t, 0, tabTop, w, tabH)

	sec := a.islandSection60
	if sec < 0 || sec >= len(islandSectionNames60) {
		sec = 0
	}
	scrollH := max(float32(0), h-bodyTop)
	state := &a.settingsPanel
	prevH := a.islandSectionH60[sec]
	if prevH > 0 {
		a.applyPendingIslandScroll(c, scrollH, sec)
	}
	scroller := ui.Scroll(c.Key(fmt.Sprintf("island60-section-%d", sec))).Absolute().
		Left(0).Top(bodyTop).Width(w).Height(scrollH).Scrollbars(true).TrackScroll(&a.islandSectionScroll60[sec])
	scroller.Children(func() {
		page := ui.Box(c).FillWidth().Height(prevH)
		page.Children(func() {
			clear(state.targetY)
			clear(state.targetH)
			measured := a.island60SectionBody(c, t, 0, 0, w) + 20
			if measured != a.islandSectionH60[sec] {
				a.islandSectionH60[sec] = measured
				c.AnimationFrame()
			}
			if prevH >= measured && measured > 0 {
				a.applyPendingIslandScroll(c, scrollH, sec)
			}
		})
	})
	a.contentH[PageIsland60] = bodyTop + a.islandSectionH60[sec]
	a.Scroll[PageIsland60] = a.islandSectionScroll60[sec]
	scrollEdges60(c, t, &a.islandSectionScroll60[sec], w, scrollH)
}

func (a *App) applyPendingIslandScroll(c *ui.Context, viewportH float32, sec int) {
	state := &a.settingsPanel
	if state.pendingTarget == "" {
		return
	}
	targetY, ok := state.targetY[state.pendingTarget]
	if !ok {
		return
	}
	desired := max(float32(0), targetY-24)
	maxScroll := max(float32(0), a.islandSectionH60[sec]-viewportH)
	if a.islandSectionScroll60[sec].MaxY > 0 && a.islandSectionScroll60[sec].MaxY < maxScroll {
		maxScroll = a.islandSectionScroll60[sec].MaxY
	}
	if desired > maxScroll {
		desired = maxScroll
	}
	a.islandSectionScroll60[sec].Y = desired
	state.pendingTarget = ""
	c.AnimationFrame()
}

func (a *App) islandSectionTabs60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	hc := c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99
	left := x
	pillH := max(float32(30), h-4)
	pillY := y + (h-pillH)/2
	for i, name := range islandSectionNames60 {
		idx := i
		active := a.islandSection60 == idx
		tw := textWidth60(name, 13) + 22
		btn := ui.ButtonBase(c.Key(fmt.Sprintf("island-tab-%d", idx))).Absolute().
			Left(left).Top(pillY).Width(tw).Height(pillH).Radius(pillH / 2).
			Label("灵动岛分组 " + name).AccessSelected(active).Cursor(ui.CursorPointer)
		if active {
			if hc {
				btn.Background(Col(t.controlSelected)).Border(1, Col(t.border))
			} else {
				btn.Background(AlphaCol(t.blue, 0.14))
			}
		} else if btn.Hovered() {
			btn.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
		}
		couiPressMotion(c, t.reducedMotion, &btn, true, true, tw*pillH)
		if btn.Clicked() && !active {
			a.islandSection60 = idx
			a.islandSectionScroll60[idx] = ui.ScrollState{}
			a.islandSectionH60[idx] = 0
		}
		ink := t.secondary
		weight := 500
		if active {
			ink = t.blue
			weight = 600
		} else if btn.Hovered() {
			ink = t.text
		}
		btn.Children(func() {
			centered60(c, name, 0, 0, tw, pillH, 13, ink, weight).IgnoreInput(true)
		})
		left += tw + 8
	}
}

// island60Page renders the full PageIsland60 body in non-workspace contexts (e.g., legacy fallback).
func (a *App) island60Page(c *ui.Context, x, y, w float32) float32 {
	t := theme60(&a.Palette)
	ts := textScale(c)
	previewH := float32(196)
	tabH := float32(36)
	if ts > 1.01 {
		previewH *= 1 + (ts-1)*0.25
		tabH = max(tabH, LineHeight(13*ts)+14)
	}
	a.islandPreviewCard60(c, &t, x, y, w, previewH)
	tabY := y + previewH + 14
	a.islandSectionTabs60(c, &t, x, tabY, w, tabH)
	return a.island60SectionBody(c, &t, x, tabY+tabH+14, w)
}

func (a *App) island60SectionBody(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	p := a.settingsPalette60()
	switch a.islandSection60 {
	case islandSectionAppearance:
		curY := a.islandTabSize(c, &p, x, y, w)
		curY = a.islandTabMaterial(c, &p, x, curY, w)
		curY = a.islandHeading(c, &p, "音乐卡片布局编辑器", x, curY, w)
		a.markSettingControl(c, &p, "MusicLayoutEditor", x, curY, w, 64)
		return a.musicLayoutEditor(c, &p, x, curY, w)
	case islandSectionInteraction:
		return a.islandTabGestures(c, &p, x, y, w)
	case islandSectionMotion:
		return a.islandTabMotion(c, &p, x, y, w)
	case islandSectionMultiMonitor:
		nextY := a.multiMonitorBody(c, &p, x, y, w)
		return a.fileShelfSettingsBody(c, &p, x, nextY+8, w)
	default:
		ts := textScale(c)
		const columnGap float32 = 16
		const verticalGap float32 = 16
		appearanceH := float32(414)
		if ts > 1.01 {
			appearanceH *= 1 + (ts-1)*0.35
		}
		if w/ts < 760 {
			curY := a.islandPersistent60(c, t, x, y, w) + verticalGap
			a.islandAppearance60(c, t, x, curY, w, appearanceH)
			curY += appearanceH + verticalGap
			return a.islandModules60(c, t, x, curY, w)
		}
		leftW := (w - columnGap) * 530 / 1000
		rightW := w - columnGap - leftW
		leftBottom := a.islandPersistent60(c, t, x, y, leftW)
		appearanceY := leftBottom + verticalGap
		a.islandAppearance60(c, t, x, appearanceY, leftW, appearanceH)
		leftBottom = appearanceY + appearanceH
		rightBottom := a.islandModules60(c, t, x+leftW+columnGap, y, rightW)
		return max(leftBottom, rightBottom)
	}
}

// ---------------------------------------------------------------------------
// Live preview

func (a *App) islandPreviewCard60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	card60(c, t, x, y, w, h, 14)
	heading60(c, "灵动岛实时预览", x+22, y+14, 15, t.text, w-336)
	Button60(c, t, "练习手势", x+w-302, y+10, 96, 30, "练习手势", "", 1, true, a.startGestureTutorial)
	segmented60(c, t, []string{"收起", "双活", "展开"}, x+w-194, y+10, 172, 30, a.islandPreview60, func(i int) {
		a.islandPreview60 = i
	})
	state := &a.nativeIslandPreview60
	if !a.Connected {
		state.frame = nil
	} else {
		a.requestIslandPreview60(c)
	}
	areaH := h - 52
	if a.Connected && state.frame != nil && state.mode == a.islandPreview60 {
		ui.Image(c, state.frame.Bitmap).Absolute().Left(x + 12).Top(y + 44).Width(w - 24).Height(areaH).Fit(ui.Contain).IgnoreInput(true)
		return
	}
	message := "正在连接灵动岛…"
	ink := t.secondary
	if a.Connected {
		message = "正在读取原生预览…"
		if state.mode == a.islandPreview60 && state.err != "" {
			message = state.err
		}
	} else if connErr := strings.TrimSpace(a.ConnErr); connErr != "" {
		message = connErr
		ink = t.red
	} else if !a.packetAt.IsZero() {
		message = "灵动岛未连接，请先启动主程序。"
		ink = t.red
	}
	centered60(c, message, x+14, y+44, w-28, areaH, 13, ink, 400).IgnoreInput(true)
}

type nativeIslandPreview60 struct {
	mode    int
	key     string
	pending bool
	at      time.Time
	frame   *layoutPreviewFrame
	err     string
}

func (a *App) islandPreviewCache60(options map[string]any) (string, bool) {
	frame := a.lyricFrame()
	key := layoutJSON([]any{
		options, a.State["activeComponent"], a.State["components"],
		a.State["songId"], a.State["title"], a.State["artist"], a.State["isPlaying"],
		a.State["fullscreenSuppressed"], frame["currentLine"], frame["currentTranslation"],
		a.musicPreviewAppearance(),
	})
	static := a.islandPreview60 != 1 && a.State["isPlaying"] != true && a.State["activeComponent"] == "music"
	return key, static
}

func (a *App) requestIslandPreview60(c *ui.Context) {
	if a.Win == nil || !a.centerVisible {
		return
	}
	state := &a.nativeIslandPreview60
	if state.pending {
		return
	}
	native := a.readIslandNative60()
	mode := a.islandPreview60
	options := map[string]any{
		"mode":   mode,
		"mini":   false,
		"radius": native.cornerRadius,
		"gap":    native.topGap,
		"dual":   native.dualSatellite,
	}
	key, static := a.islandPreviewCache60(options)
	if state.key == key && state.frame != nil && static {
		return
	}
	interval := 350 * time.Millisecond
	if state.key == key {
		interval = 2 * time.Second
	}
	if remaining := interval - time.Since(state.at); remaining > 0 {
		c.After(remaining)
		return
	}
	state.pending, state.at = true, time.Now()
	a.startAsync(func() {
		reply, err := a.requestIsland60("islandPreview", options)
		var frame *layoutPreviewFrame
		var img image.Image
		if err == nil {
			frame, img, err = decodeLayoutPreview(reply)
		}
		a.applyAsync(func() {
			state.pending = false
			if (a.Page != PageIsland60 && !(a.Page == PageSettings && a.SettingsTab == tabIslandOverview)) || !a.Connected {
				return
			}
			state.mode, state.key = mode, key
			if err != nil {
				state.frame, state.err = nil, a.inlineMappedError("灵动岛预览", "预览加载", err)
				return
			}
			frame.Bitmap = ui.NewBitmap(img)
			state.frame, state.err = frame, ""
		})
	})
}

func (a *App) requestIsland60(name string, value any) (map[string]any, error) {
	if a.onRequest != nil {
		return a.onRequest(name, value)
	}
	return island.Request(name, value)
}

// ---------------------------------------------------------------------------
// 形态与位置 / 上岛模块与排序

func (a *App) islandAppearance60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	card60(c, t, x, y, w, h, themes.RadiusCard60)
	heading60(c, "形态与位置", x+22, y+18, 15, t.text, 160)
	native := a.readIslandNative60()

	curY := y + 48
	// 行 1：顶部悬空距滑块（高 72，拖动防抖 + 松手即时提交）
	a.markSettingControl(c, &a.Palette, "IslandTopGap", x+12, curY, w-24, 72)
	label60(c, "顶部悬空距", x+22, curY+14, 13, t.text, 500, 160)
	rightLabel60(c, fmt.Sprintf("%.0f px", native.topGap), x+w-22-72, curY+14, 72, 13, t.blue, false)
	slider60Live(c, t, "island-top-gap", x+22, curY+38, w-44, 24, native.topGap, 0, 24,
		func(value float64) { a.commitIslandSlider60("IslandTopGap", math.Round(value), false) },
		func(value float64) { a.commitIslandSlider60("IslandTopGap", math.Round(value), true) },
	)
	curY += 72
	rule60(c, t, x+22, curY, w-44)

	// 行 2：展开圆角滑块（高 72）
	a.markSettingControl(c, &a.Palette, "MotionRadius", x+12, curY, w-24, 72)
	label60(c, "展开圆角", x+22, curY+14, 13, t.text, 500, 160)
	rightLabel60(c, fmt.Sprintf("%.0f px", native.cornerRadius), x+w-22-72, curY+14, 72, 13, t.blue, false)
	slider60Live(c, t, "island-corner", x+22, curY+38, w-44, 24, native.cornerRadius, 8, 48,
		func(value float64) { a.commitIslandSlider60("MotionRadius", math.Round(value), false) },
		func(value float64) { a.commitIslandSlider60("MotionRadius", math.Round(value), true) },
	)
	curY += 72
	rule60(c, t, x+22, curY, w-44)

	// 行 3：双活分离卫星岛开关（高 56）
	a.markSettingControl(c, &a.Palette, "IslandDualSatellite", x+12, curY, w-24, 56)
	label60(c, "双活分离卫星岛", x+22, curY+9, 13, t.text, 500, w-108)
	label60(c, "同时播放音乐和计时时，拆出独立圆岛", x+22, curY+29, 12, t.secondary, 400, w-108)
	toggle60(c, t, "双活分离卫星岛", x+w-22-44, curY+16, native.dualSatellite, func() {
		a.commitIslandSetting60("IslandDualSatellite", !native.dualSatellite)
	})
	curY += 56
	rule60(c, t, x+22, curY, w-44)

	// 行 4：全屏自动隐藏开关（高 56，唯一入口）
	a.markSettingControl(c, &a.Palette, "HideIslandWhenFullscreen", x+12, curY, w-24, 56)
	label60(c, "全屏自动隐藏", x+22, curY+9, 13, t.text, 500, w-108)
	label60(c, "检测到全屏视频或游戏窗口时自动收起", x+22, curY+29, 12, t.secondary, 400, w-108)
	toggle60(c, t, "全屏应用自动隐藏", x+w-22-44, curY+16, native.hideFullscreen, func() {
		a.commitIslandSetting60("HideIslandWhenFullscreen", !native.hideFullscreen)
	})
	curY += 56
	rule60(c, t, x+22, curY, w-44)

	// 行 5：显示器选择
	label60(c, "显示器", x+22, curY+19, 13, t.text, 500, 80)
	a.islandDisplayPicker(c, x+w-22-210, curY+12, 210, 32)
}

// slider60 按 §2.5 规格渲染滑块：bg.inset 轨道 + accent 填充 + 18px 白色带投影圆钮。
func slider60(c *ui.Context, t *tokens60, label string, x, y, w, h float32, value, minV, maxV float64, onCommit func(float64)) {
	slider60Live(c, t, label, x, y, w, h, value, minV, maxV, nil, onCommit)
}

// slider60Live extends slider60 with an optional onDrag callback fired when the
// knob moves while held (used for debounced instant-apply sliders).
func slider60Live(c *ui.Context, t *tokens60, label string, x, y, w, h float32, value, minV, maxV float64, onDrag, onCommit func(float64)) {
	st := sliderDrags[label]
	if st == nil {
		st = &sliderDrag{}
		sliderDrags[label] = st
	}
	fracOf := func(v float64) float64 {
		if maxV <= minV {
			return 0
		}
		return clamp01((v - minV) / (maxV - minV))
	}
	knob := accessibleSliderBase(c, &st.frac, 0, 1, x, y, w, h, label, tokens60FocusRingColor(t))
	if span := maxV - minV; span > 1 {
		knob.Step(1.0 / span)
	}
	prevFrac, hadPrev := st.frac, st.hadPrev
	pressed := accessibleSliderSync(st, knob, fracOf(value), func(frac float64, _ sliderCommitKind) {
		if onCommit != nil {
			onCommit(minV + clamp01(frac)*(maxV-minV))
		}
	})
	if pressed && onDrag != nil && (!hadPrev || math.Abs(st.frac-prevFrac) > 1e-6) {
		onDrag(minV + clamp01(st.frac)*(maxV-minV))
	}
	knob.Children(func() {
		slider60VisualMotion(c, t, knob, "coui-seekbar-"+label, w, h, st.frac, true, pressed, knob.Hovered())
	})
}

// ---------------------------------------------------------------------------
// 上岛模块与排序（仅原生支持开关的模块显示开关，拖拽排序即时提交）

func (a *App) islandModules60(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	native := a.readIslandNative60()
	const rowH float32 = 64
	cardH := float32(72) + float32(len(native.order))*rowH + 14
	card60(c, t, x, y, w, cardH, themes.RadiusCard60)
	a.markSettingControl(c, &a.Palette, "IslandModuleOrder", x, y, w, cardH)
	heading60(c, "上岛模块与排序", x+22, y+18, 15, t.text, w-44)
	label60(c, "拖拽调整优先级，开启后将实时响应系统事件", x+22, y+40, 12, t.secondary, 400, w-44)

	drag := &a.islandModuleDrag60
	count := len(native.order)
	for i, key := range native.order {
		idx := i
		key := key
		label := islandModuleLabels60[key]
		cursor := y + 68 + float32(i)*rowH
		handle := ui.ButtonBase(c.Key("island-module-handle-" + key)).Absolute().Left(x + 16).Top(cursor + 14).Width(24).Height(36).Radius(6).Label("拖动调整" + label[0] + "顺序").Cursor(ui.CursorGrab)
		applyFocusRing(&handle, tokens60FocusRingColor(t), 2)
		handle.HandleInput(func(ev ui.InputEvent) bool {
			if ev.Kind == ui.InputPointerUp && ev.Canceled && drag.key == key {
				*drag = islandModuleDrag60{}
			}
			if handleVerticalReorderKeys(ev, idx, count, func(from, to int) {
				a.moveIslandModule60(from, to)
				c.AnimationFrame()
			}) {
				return true
			}
			return false
		})
		if _, dy, held := handle.Dragged(); held {
			if drag.key != key {
				*drag = islandModuleDrag60{key: key, target: i}
			}
			drag.dy += dy
			drag.target = min(len(native.order)-1, max(0, i+int(math.Round(float64(drag.dy/rowH)))))
			handle.Cursor(ui.CursorGrabbing)
		} else if drag.key == key {
			a.moveIslandModule60(i, drag.target)
			*drag = islandModuleDrag60{}
			c.AnimationFrame()
		}
		if drag.key != "" && drag.target == i {
			ui.Box(c).Absolute().Left(x + 44).Top(cursor + 2).Width(w - 66).Height(rowH - 4).Radius(14).Background(Col(t.rowActive)).IgnoreInput(true)
		} else if i > 0 {
			rule60(c, t, x+16, cursor, w-32)
		}
		dotColor := t.muted
		if drag.key == key || handle.Hovered() {
			handle.Background(Col(t.rowActive))
			dotColor = t.blue
		}
		handle.Children(func() {
			for col := 0; col < 2; col++ {
				for row := 0; row < 3; row++ {
					ui.Box(c).Absolute().Left(8 + float32(col)*5).Top(10 + float32(row)*6.5).Width(2.5).Height(2.5).Radius(1.25).Background(Col(dotColor)).IgnoreInput(true)
				}
			}
		})
		label60(c, label[0], x+46, cursor+12, 13, t.text, 500, max(float32(80), w-196))
		label60(c, label[1], x+46, cursor+33, 12, t.secondary, 400, max(float32(80), w-196))
		reorderActionButtons60(c, t, "island-module-"+key, label[0], x+w-142, cursor+19, idx, count, func(from, to int) {
			a.moveIslandModule60(from, to)
			c.AnimationFrame()
		})
		switch key {
		case "devices":
			on := native.devices
			toggle60(c.Key("island-module-toggle-"+key), t, label[0], x+w-62, cursor+20, on, func() {
				a.commitIslandSetting60("DeviceRemindersEnabled", !on)
			})
		case "verification":
			on := native.verification
			toggle60(c.Key("island-module-toggle-"+key), t, label[0], x+w-62, cursor+20, on, func() {
				a.commitIslandSetting60("VerificationCodeEnabled", !on)
			})
		case "clipboard":
			on := native.clipboardEnabled
			toggle60(c.Key("island-module-toggle-"+key), t, label[0], x+w-62, cursor+20, on, func() {
				a.commitIslandSetting60("ClipboardEnabled", !on)
			})
		case "quota":
			on := native.quotaEnabled
			toggle60(c.Key("island-module-toggle-"+key), t, label[0], x+w-62, cursor+20, on, func() {
				a.commitIslandQuota60(!on)
			})
		default:
			// music 与 focus 尚无原生显隐开关 IPC，不渲染伪开关，保留拖拽排序优先级。
			ui.Box(c).Absolute().Left(x + w - 76).Top(cursor + 21).Width(56).Height(22).Radius(11).
				Background(Col(t.inset)).IgnoreInput(true)
			centered60(c, "默认启用", x+w-76, cursor+21, 56, 22, 11, t.secondary, 500).IgnoreInput(true)
		}
	}
	return y + cardH
}

type islandModuleDrag60 struct {
	key    string
	dy     float32
	target int
}

func (a *App) moveIslandModule60(from, to int) {
	order := a.readIslandNative60().order
	if from == to || from < 0 || to < 0 || from >= len(order) || to >= len(order) {
		return
	}
	key := order[from]
	next := slices.Clone(order)
	if from < to {
		copy(next[from:to], next[from+1:to+1])
	} else {
		copy(next[to+1:from+1], next[to:from])
	}
	next[to] = key
	a.commitIslandSetting60("IslandModuleOrder", next)
}
