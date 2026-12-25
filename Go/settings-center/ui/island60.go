// E — DotIsle 1.0 island style and layout editor. The preview is a real MyGo
// render of the live island state and the pending draft; unsupported native
// fields are stored in the Go center's local island-editor preferences and the
// seam is recorded for the coordinator instead of editing Rust.
package ui

import (
	"fmt"
	"image"
	"maps"
	"math"
	"path/filepath"
	"slices"
	"strings"
	"time"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

type islandNativeUpdate60 struct {
	key, label string
	value      any
}

// islandNativeState60 is the last observed native value for every field the
// E page mirrors into a native setting. Known is false when the current
// snapshot does not carry the key; the draft then keeps a legacy local fallback
// without treating that fallback as native state.
type islandNativeState60 struct {
	sizeMode            string // "classic" or "mini"
	hideFullscreen      bool
	cornerRadius        float64
	devices             bool
	verification        bool
	quotaEnabled        bool
	sizeKnown           bool
	hideKnown           bool
	radiusKnown         bool
	topGap              float64
	dualSatellite       bool
	gapKnown, dualKnown bool
	devicesKnown        bool
	verificationKnown   bool
	quotaKnown          bool
	order               []string
}

type islandDraft60 struct {
	loaded         bool
	dirty          bool
	sizeMode       string // "classic" = floating island, "mini" = mini capsule
	topGap         float64
	cornerRadius   float64
	dualSatellite  bool
	hideFullscreen bool
	modules        map[string]bool
	order          []string
	// native is the baseline used to tell an untouched field (still equal to
	// the last snapshot value) from a user edit. Native-backed fields must
	// follow the snapshot instead of a stale local mirror.
	native islandNativeState60
}

var islandModuleLabels60 = map[string][2]string{
	"music":        {"音乐与歌词", "封面、逐字歌词，滚轮调节音量"},
	"devices":      {"设备连接与电量", "耳机、鼠标与手柄连接即时弹出"},
	"verification": {"验证码与消息", "识别短信验证码并隐藏通知正文"},
	"focus":        {"专注与喝水提醒", "番茄钟卫星岛与喝水打卡"},
	"quota":        {"AI 额度监控（可选扩展）", "追踪常用 AI 模型配额与余额"},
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

// readIslandNative60 reads the native-backed E fields from the latest snapshot.
// Motion keys are nested in the Rust settings object (Motion.Radius); a flat
// MotionRadius is accepted only for legacy QA fixtures that predate the nested
// object. Absent keys stay unknown instead of being treated as a value.
func (a *App) readIslandNative60() islandNativeState60 {
	var native islandNativeState60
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
		native.topGap, native.gapKnown = gap, true
	}
	if dual, ok := settings["IslandDualSatellite"].(bool); ok {
		native.dualSatellite, native.dualKnown = dual, true
	}
	if size, ok := settings["IslandSizeMode"].(string); ok {
		switch size {
		case "Mini":
			native.sizeMode, native.sizeKnown = "mini", true
		case "Classic":
			native.sizeMode, native.sizeKnown = "classic", true
		}
	}
	if value, ok := settings["HideIslandWhenFullscreen"].(bool); ok {
		native.hideFullscreen, native.hideKnown = value, true
	}
	if motion, ok := settings["Motion"].(map[string]any); ok {
		if value, ok := numeric60(motion["Radius"]); ok {
			native.cornerRadius, native.radiusKnown = clampRadius60(value), true
		}
	} else if value, ok := numeric60(settings["MotionRadius"]); ok {
		native.cornerRadius, native.radiusKnown = clampRadius60(value), true
	}
	if value, ok := settings["DeviceRemindersEnabled"].(bool); ok {
		native.devices, native.devicesKnown = value, true
	}
	if value, ok := settings["VerificationCodeEnabled"].(bool); ok {
		native.verification, native.verificationKnown = value, true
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

func (a *App) ensureIslandDraft60() {
	if a.islandDraft.loaded {
		return
	}
	native := a.readIslandNative60()
	d := islandDraft60{
		loaded:         true,
		sizeMode:       "classic",
		topGap:         12,
		cornerRadius:   38,
		dualSatellite:  true,
		hideFullscreen: true,
		modules:        map[string]bool{"music": true, "devices": true, "verification": true, "focus": true, "quota": false},
		order:          []string{"music", "devices", "verification", "focus", "quota"},
	}
	// Native-backed fields are seeded from the snapshot first. The local file is
	// a legacy mirror of some of these fields and must never override live native
	// state on open; it only supplies a fallback when the snapshot lacks the key.
	if native.sizeKnown {
		d.sizeMode = native.sizeMode
	}
	if native.hideKnown {
		d.hideFullscreen = native.hideFullscreen
	}
	if native.radiusKnown {
		d.cornerRadius = native.cornerRadius
	}
	if native.devicesKnown {
		d.modules["devices"] = native.devices
	}
	if native.verificationKnown {
		d.modules["verification"] = native.verification
	}
	if native.quotaKnown {
		d.modules["quota"] = native.quotaEnabled
	}
	if a.Data != "" {
		if saved, err := prefs.LoadIslandEditor(filepath.Join(a.Data, "island-editor.json")); err == nil {
			// Preview-only fields always come from the local draft.
			d.topGap = saved.TopGap
			d.dualSatellite = saved.DualSatellite
			if len(saved.ModuleOrder) > 0 {
				d.order = sanitizeModuleOrder60(saved.ModuleOrder)
			}
			for key, visible := range saved.ModuleVisibility {
				if key == "music" || key == "focus" {
					d.modules[key] = visible
				}
			}
			if !native.radiusKnown {
				d.cornerRadius = saved.ExpandedCornerRadius
			}
			if !native.devicesKnown {
				if visible, ok := saved.ModuleVisibility["devices"]; ok {
					d.modules["devices"] = visible
				}
			}
			if !native.verificationKnown {
				if visible, ok := saved.ModuleVisibility["verification"]; ok {
					d.modules["verification"] = visible
				}
			}
			if !native.quotaKnown {
				if visible, ok := saved.ModuleVisibility["quota"]; ok {
					d.modules["quota"] = visible
				}
			}
		}
	}
	if native.gapKnown {
		d.topGap = native.topGap
	} else {
		native.topGap = d.topGap
	}
	if native.dualKnown {
		d.dualSatellite = native.dualSatellite
	} else {
		native.dualSatellite = d.dualSatellite
	}
	d.native = native
	// The baseline must equal the rendered draft even when a key was absent so
	// that the next snapshot can distinguish an untouched field from a user edit.
	if !native.sizeKnown {
		d.native.sizeMode = d.sizeMode
	}
	if !native.hideKnown {
		d.native.hideFullscreen = d.hideFullscreen
	}
	if !native.radiusKnown {
		d.native.cornerRadius = d.cornerRadius
	}
	if !native.devicesKnown {
		d.native.devices = d.modules["devices"]
	}
	if !native.verificationKnown {
		d.native.verification = d.modules["verification"]
	}
	if !native.quotaKnown {
		d.native.quotaEnabled = d.modules["quota"]
	}
	if native.order != nil {
		d.order = slices.Clone(native.order)
	} else {
		d.native.order = slices.Clone(d.order)
	}
	a.islandDraft = d
}

func sanitizeModuleOrder60(order []string) []string {
	out := []string{}
	seen := map[string]bool{}
	for _, key := range order {
		if _, ok := islandModuleLabels60[key]; ok && !seen[key] {
			out = append(out, key)
			seen[key] = true
		}
	}
	for _, key := range []string{"music", "devices", "verification", "focus", "quota"} {
		if !seen[key] {
			out = append(out, key)
		}
	}
	return out
}

// syncIslandNative60 folds the latest native snapshot into the open E draft.
// A native-backed field that still equals the last observed native value is
// untouched, so it follows the snapshot (external edit or reconnect). A field
// the user changed is kept as apply intent. The baseline is refreshed either
// way so a later snapshot is compared with the current native state.
func (a *App) syncIslandNative60(d *islandDraft60) {
	native := a.readIslandNative60()
	if native.order != nil {
		if slices.Equal(d.order, d.native.order) && !slices.Equal(d.order, native.order) {
			d.order = slices.Clone(native.order)
		}
		d.native.order = native.order
	}
	if native.gapKnown {
		if d.topGap == d.native.topGap {
			d.topGap = native.topGap
		}
		d.native.topGap, d.native.gapKnown = native.topGap, true
	}
	if native.dualKnown {
		if d.dualSatellite == d.native.dualSatellite {
			d.dualSatellite = native.dualSatellite
		}
		d.native.dualSatellite, d.native.dualKnown = native.dualSatellite, true
	}
	if native.sizeKnown {
		if d.sizeMode == d.native.sizeMode {
			d.sizeMode = native.sizeMode
		}
		d.native.sizeMode, d.native.sizeKnown = native.sizeMode, true
	}
	if native.hideKnown {
		if d.hideFullscreen == d.native.hideFullscreen {
			d.hideFullscreen = native.hideFullscreen
		}
		d.native.hideFullscreen, d.native.hideKnown = native.hideFullscreen, true
	}
	if native.radiusKnown {
		if d.cornerRadius == d.native.cornerRadius {
			d.cornerRadius = native.cornerRadius
		}
		d.native.cornerRadius, d.native.radiusKnown = native.cornerRadius, true
	}
	if native.devicesKnown {
		if d.modules["devices"] == d.native.devices {
			d.modules["devices"] = native.devices
		}
		d.native.devices, d.native.devicesKnown = native.devices, true
	}
	if native.verificationKnown {
		if d.modules["verification"] == d.native.verification {
			d.modules["verification"] = native.verification
		}
		d.native.verification, d.native.verificationKnown = native.verification, true
	}
	if native.quotaKnown {
		if d.modules["quota"] == d.native.quotaEnabled {
			d.modules["quota"] = native.quotaEnabled
		}
		d.native.quotaEnabled, d.native.quotaKnown = native.quotaEnabled, true
	}
}

func (a *App) islandHeader60(c *ui.Context, t *tokens60, right float32) {
	Button60(c, t, "重置默认", right-216, 18, 96, 34, "重置默认", "", 1, true, func() {
		d := a.islandDraft
		d.sizeMode = "classic"
		d.topGap = 3
		d.cornerRadius = 38
		d.dualSatellite = true
		d.hideFullscreen = true
		d.modules = map[string]bool{"music": true, "devices": true, "verification": true, "focus": true, "quota": false}
		d.order = []string{"music", "devices", "verification", "focus", "quota"}
		d.dirty = true
		a.islandDraft = d
	})
	Button60(c, t, "应用更改", right-110, 18, 110, 34, "应用更改", "", 0, true, a.applyIsland60)
}

func (a *App) island60Page(c *ui.Context, x, y, w float32) float32 {
	a.ensureIslandDraft60()
	t := theme60(&a.Palette)
	const verticalGap float32 = 16
	const columnGap float32 = 16
	cursor := y

	// 分区 1：新手快速上手与交互速查（直击 Issue #30 痛点：解决初次上手懵懂与找不到教程问题）
	cursor = couiCategory60(c, &t, "快速上手与交互指南", x, cursor, w)
	cursor = a.islandQuickGuide60(c, &t, x, cursor, w) + verticalGap

	// 分区 2：灵动岛实时预览与屏幕小条
	cursor = couiCategory60(c, &t, "灵动岛实时预览与屏幕常驻", x, cursor, w)
	previewH := float32(208)
	a.islandPreviewCard60(c, &t, x, cursor, w, previewH)
	cursor += previewH + verticalGap
	cursor = a.islandPersistent60(c, &t, x, cursor, w) + verticalGap

	// 分区 3：媒体播放与实时状态（从原概览页拆入，与灵动岛自然联动）
	cursor = couiCategory60(c, &t, "媒体播放与系统状态", x, cursor, w)
	const mediaH float32 = 246
	if w >= 720 {
		musicW := (w - columnGap) * 580 / 950
		statusW := w - columnGap - musicW
		a.musicCard60(c, &t, x, cursor, musicW, mediaH)
		a.islandLiveStatusCard60(c, &t, x+musicW+columnGap, cursor, statusW, mediaH)
		cursor += mediaH + verticalGap
	} else {
		a.musicCard60(c, &t, x, cursor, w, mediaH)
		cursor += mediaH + verticalGap
		a.islandLiveStatusCard60(c, &t, x, cursor, w, mediaH)
		cursor += mediaH + verticalGap
	}

	// 分区 4：形态外观与上岛模块编排
	cursor = couiCategory60(c, &t, "外观样式与模块编排", x, cursor, w)
	lowerH := float32(450)
	leftW := (w - columnGap) * 570 / 950
	rightW := w - columnGap - leftW
	a.islandAppearance60(c, &t, x, cursor, leftW, lowerH)
	a.islandModules60(c, &t, x+leftW+columnGap, cursor, rightW, lowerH)
	return cursor + lowerH
}

// islandQuickGuide60 渲染 COUI 17 风格的新手速查与实操引导卡（支持展开/收起）。
func (a *App) islandQuickGuide60(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	if a.guideCollapsed60 {
		const compactH float32 = 60
		card60(c, t, x, y, w, compactH, themes.RadiusCard60)
		ui.Box(c).Absolute().Left(x + 18).Top(y + 14).Width(32).Height(32).Radius(16).
			Background(Col(t.rowActive)).IgnoreInput(true).Children(func() {
			icon60(c, "play_arrow", 8, 8, 16, t.blue)
		})
		heading60(c, "交互速查与 30 秒实操教程", x+60, y+12, 14, t.text, max(120, w-290))
		label60(c, "点击/悬停展开 · 滚轮切活动 · 拖向屏边贴边 · 右键隐藏", x+60, y+34, 12, t.secondary, 400, max(120, w-290)).Clip()
		Button60(c, t, "展开指南", x+w-206, y+14, 78, 32, "展开指南", "", 1, true, func() {
			a.guideCollapsed60 = false
		})
		Button60(c, t, "实操教程", x+w-120, y+14, 102, 32, "实操教程", "play_arrow", 0, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
		return y + compactH
	}

	const guideH float32 = 166
	card60(c, t, x, y, w, guideH, themes.RadiusCard60)
	ui.Box(c).Absolute().Left(x + 20).Top(y + 18).Width(36).Height(36).Radius(18).
		Background(Col(t.rowActive)).IgnoreInput(true).Children(func() {
		icon60(c, "play_arrow", 10, 10, 16, t.blue)
	})
	heading60(c, "不知道怎么用？30 秒看懂点屿全部手势", x+66, y+16, 15, t.text, max(140, w-320))
	label60(c, "所有修改实时生效于屏幕顶部灵动岛，点击右侧按钮可直接真机演练", x+66, y+38, 12, t.secondary, 400, max(140, w-320)).Clip()

	Button60(c, t, "收起指南", x+w-226, y+18, 72, 34, "收起", "", 1, true, func() {
		a.guideCollapsed60 = true
	})
	Button60(c, t, "开始 30 秒教程", x+w-146, y+18, 126, 34, "30 秒教程", "play_arrow", 0, true, func() {
		a.startGestureTutorial()
		a.Refresh()
	})

	steps := [3]struct {
		badge, title, detail string
		color                uint32
	}{
		{"① 展开控制", "点击或悬停顶部胶囊", "展开后可直接切歌、拖进度条、调音量或切换播放器", t.blue},
		{"② 切换活动", "胶囊上滚动鼠标滚轮", "在音乐、番茄钟、待办与常驻微件间极速切换", t.focus},
		{"③ 贴边与隐藏", "拖向屏边 / 右键隐藏", "拖到左右屏边变身侧边歌词岛；右键暂时收起防遮挡", t.green},
	}
	const gap float32 = 12
	stepW := (w - 40 - gap*2) / 3
	stepY := y + 68
	const stepH float32 = 80
	for i, step := range steps {
		sx := x + 20 + float32(i)*(stepW+gap)
		ui.Box(c).Absolute().Left(sx).Top(stepY).Width(stepW).Height(stepH).Radius(themes.RadiusInset60).
			Background(Col(t.inset)).IgnoreInput(true)
		chip60(c, t, step.badge, sx+12, stepY+10, 82, 22, step.color, false)
		heading60(c, step.title, sx+12, stepY+36, 13, t.text, stepW-24)
		label60(c, step.detail, sx+12, stepY+56, 12, t.secondary, 400, stepW-24).Clip()
	}
	return y + guideH
}

// islandLiveStatusCard60 承接原概览页的系统实时状态（天气、电池、连接）并提供直达常用设置的快捷胶囊。
func (a *App) islandLiveStatusCard60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	card60(c, t, x, y, w, h, themes.RadiusCard60)
	heading60(c, "系统实时状态", x+20, y+18, 15, t.text, w-120)
	Button60(c, t, "更多设置", x+w-92, y+14, 72, 28, "设置 ›", "", 2, true, func() {
		a.openSettings(TabRoot)
	})

	// 复用原概览页实时状态主体（天气 / 电量 / 运行连接）
	ui.Box(c).Absolute().Left(x + 16).Top(y + 52).Width(w - 32).Height(136).Radius(themes.RadiusInset60).
		Background(Col(t.inset)).IgnoreInput(true)
	a.statusBody60(c, t, x+16, y+52, w-32, 136)

	// 底部快捷跳转胶囊：消除找不到音乐/通知/外观设置的困扰
	btnY := y + h - 46
	const gap float32 = 8
	bw := (w - 32 - gap*2) / 3
	Button60(c, t, "音乐与歌词设置", x+16, btnY, bw, 32, "音乐歌词", "", 1, true, func() {
		a.openSettings(132)
	})
	Button60(c, t, "通知与提醒设置", x+16+bw+gap, btnY, bw, 32, "通知提醒", "", 1, true, func() {
		a.openSettings(2)
	})
	Button60(c, t, "灵动岛高级设置", x+16+(bw+gap)*2, btnY, bw, 32, "高级设置", "", 1, true, func() {
		a.openSettings(128)
	})
}

// ---------------------------------------------------------------------------
// Live preview

func (a *App) islandPreviewCard60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	card60(c, t, x, y, w, h, 14)
	heading60(c, "灵动岛实时预览", x+22, y+16, 15, t.text, w-260)
	segmented60(c, t, []string{"收起", "双活", "展开"}, x+w-194, y+12, 172, 30, a.islandPreview60, func(i int) {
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
		ui.Image(c, state.frame.Bitmap).Absolute().Left(x + 12).Top(y + 46).Width(w - 24).Height(areaH).Fit(ui.Contain).IgnoreInput(true)
		return
	}
	message := "正在连接灵动岛…"
	if a.Connected {
		message = "正在读取原生预览…"
		if state.mode == a.islandPreview60 && state.err != "" {
			message = state.err
		}
	}
	centered60(c, message, x+14, y+46, w-28, areaH, 13, t.secondary, 400).IgnoreInput(true)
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
		a.islandSuppressedByFullscreen(), frame["currentLine"], frame["currentTranslation"],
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
	draft := a.islandDraft
	mode := a.islandPreview60
	options := map[string]any{"mode": mode, "mini": draft.sizeMode == "mini", "radius": draft.cornerRadius, "gap": draft.topGap, "dual": draft.dualSatellite}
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
			if a.Page != PageIsland60 || !a.Connected {
				return
			}
			state.mode, state.key = mode, key
			if err != nil {
				state.frame, state.err = nil, err.Error()
				return
			}
			frame.Bitmap = ui.NewBitmap(img)
			state.frame, state.err = frame, ""
		})
	}, func(any) {
		state.pending = false
		state.mode, state.key = mode, key
		state.at = time.Now()
		state.err = "生成灵动岛预览时发生内部异常"
	})
}

// ---------------------------------------------------------------------------
// 外观与几何 / 上岛模块

func (a *App) islandAppearance60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	card60(c, t, x, y, w, h, themes.RadiusCard60)
	heading60(c, "外观与几何", x+22, y+18, 15, t.text, 160)
	d := a.islandDraft

	// 严格按 §6.4 行高：形态 56、两条滑块各 72、两个开关行各 56
	curY := y + 48
	// 行 1：岛屿形态（高 56，已移除迷你胶囊，统一为顶部/侧边自适应悬浮灵动岛）
	label60(c, "岛屿形态", x+22, curY+8, 13, t.text, 500, 140)
	label60(c, "支持顶部悬浮与沿左右屏边拖拽吸附", x+22, curY+28, 12, t.secondary, 400, 260)
	rightLabel60(c, "标准灵动岛", x+w-22-140, curY+18, 140, 12, t.secondary, true)
	curY += 56
	rule60(c, t, x+22, curY, w-44)

	// 行 2：顶部悬空距滑块（高 72，数值采用 secondary tnum，不再用蓝色）
	label60(c, "顶部悬空距", x+22, curY+14, 13, t.text, 500, 160)
	rightLabel60(c, fmt.Sprintf("%.0f px", d.topGap), x+w-22-72, curY+14, 72, 13, t.secondary, false)
	slider60(c, t, "island-top-gap", x+22, curY+38, w-44, 24, d.topGap, 0, 24, func(value float64) {
		d := a.islandDraft
		d.topGap = math.Round(value)
		d.dirty = true
		a.islandDraft = d
	})
	curY += 72

	// 行 3：展开圆角半径滑块（高 72，数值采用 secondary tnum）
	label60(c, "展开圆角半径", x+22, curY+14, 13, t.text, 500, 160)
	rightLabel60(c, fmt.Sprintf("%.0f px", d.cornerRadius), x+w-22-72, curY+14, 72, 13, t.secondary, false)
	slider60(c, t, "island-corner", x+22, curY+38, w-44, 24, d.cornerRadius, 8, 48, func(value float64) {
		d := a.islandDraft
		d.cornerRadius = math.Round(value)
		d.dirty = true
		a.islandDraft = d
	})
	curY += 72
	rule60(c, t, x+22, curY, w-44)

	// 行 4：双活分离卫星岛开关（高 56）
	label60(c, "双活分离卫星岛", x+22, curY+9, 13, t.text, 500, w-104)
	label60(c, "同时播放音乐和计时时，拆出独立圆岛", x+22, curY+29, 12, t.secondary, 400, w-104)
	toggle60(c, t, x+w-22-40, curY+16, d.dualSatellite, func() {
		d := a.islandDraft
		d.dualSatellite = !d.dualSatellite
		d.dirty = true
		a.islandDraft = d
	})
	curY += 56
	rule60(c, t, x+22, curY, w-44)

	// 行 5：全屏应用自动隐藏开关（高 56）
	label60(c, "全屏应用自动隐藏", x+22, curY+9, 13, t.text, 500, w-104)
	label60(c, "检测到全屏视频或游戏窗口时自动收起", x+22, curY+29, 12, t.secondary, 400, w-104)
	toggle60(c, t, x+w-22-40, curY+16, d.hideFullscreen, func() {
		d := a.islandDraft
		d.hideFullscreen = !d.hideFullscreen
		d.dirty = true
		a.islandDraft = d
	})
	curY += 56
	rule60(c, t, x+22, curY, w-44)
	label60(c, "显示器", x+22, curY+19, 13, t.text, 500, 80)
	a.islandDisplayPicker(c, x+w-22-210, curY+12, 210, 32)
}

// slider60 按 §2.5 规格渲染滑块：bg.inset 轨道 + accent 填充 + 18px 白色带投影圆钮。
func slider60(c *ui.Context, t *tokens60, label string, x, y, w, h float32, value, minV, maxV float64, onCommit func(float64)) {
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
	knob := ui.SliderBase(c, &st.frac, 0, 1).Absolute().Left(x).Top(y).Width(w).Height(h).
		Label(label).FocusRing(false)
	btn, down := knob.PressedButton()
	pressed := down && btn == 0
	if pressed {
		st.held = true
		st.commit = fracOf(value)
		st.saw = true
	} else if st.held {
		st.held = false
		if onCommit != nil {
			onCommit(minV + clamp01(st.frac)*(maxV-minV))
		}
		st.commit = clamp01(st.frac)
		st.saw = true
	} else {
		if !st.saw || st.commit != fracOf(value) {
			st.commit = fracOf(value)
			st.saw = true
			st.frac = fracOf(value)
		}
	}
	st.prev = st.frac
	st.hadPrev = true
	knob.Children(func() {
		// Quiet Desktop Craft 桌面精致滑块：4px 细腻轨道 + 主题色填充 + 14px 带描边圆柄
		const trackH float32 = 4
		const thumbSize float32 = 14
		trackY := (h - trackH) / 2
		trackBox := ui.Box(c).Absolute().Left(0).Top(trackY).Width(w).Height(trackH).Radius(trackH / 2).Background(Col(t.control)).IgnoreInput(true)
		if t.highContrast {
			trackBox.Border(1, Col(t.border))
		}
		usableW := max(float32(0), w-thumbSize)
		kx := float32(st.frac) * usableW
		fillW := kx + thumbSize/2
		if fillW > 0 {
			ui.Box(c).Absolute().Left(0).Top(trackY).Width(min(w, fillW)).Height(trackH).Radius(trackH / 2).Background(Col(t.blue)).IgnoreInput(true)
		}
		knobDot := ui.Box(c).Absolute().Left(kx).Top((h-thumbSize)/2).Width(thumbSize).Height(thumbSize).Radius(thumbSize/2).
			Background(Col(0xFFFFFF)).Border(2, Col(t.blue)).IgnoreInput(true)
		if t.highContrast {
			knobDot.Background(Col(t.onBlue)).Border(2, Col(t.border))
		} else if !t.dark {
			knobDot.Shadow(0, 1, 3, 0, AlphaCol(0x000000, .20))
		}
	})
}

// ---------------------------------------------------------------------------
// 上岛模块可见性与拖拽排序

// islandModuleHasNativeToggle60 reports whether a module row maps to a real
// native IPC visibility setting. Core modules (music, focus) remain draggable
// for IslandModuleOrder without exposing placebo toggles.
func islandModuleHasNativeToggle60(key string) bool {
	switch key {
	case "devices", "verification", "quota":
		return true
	default:
		return false
	}
}

func (a *App) islandModules60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	card60(c, t, x, y, w, h, themes.RadiusCard60)
	heading60(c, "上岛模块", x+22, y+18, 15, t.text, 180)
	const rowH float32 = 60
	drag := &a.islandModuleDrag60
	for i, key := range a.islandDraft.order {
		label := islandModuleLabels60[key]
		cursor := y + 52 + float32(i)*rowH
		handle := ui.ButtonBase(c.Key("island-module-handle-" + key)).Absolute().Left(x + 16).Top(cursor + 12).Width(24).Height(36).Radius(6).Label("拖动调整" + label[0] + "顺序").Cursor(ui.CursorGrab)
		handle.HandleInput(func(ev ui.InputEvent) bool {
			if ev.Kind == ui.InputPointerUp && ev.Canceled && drag.key == key {
				*drag = islandModuleDrag60{}
			}
			return false
		})
		if _, dy, held := handle.Dragged(); held {
			if drag.key != key {
				*drag = islandModuleDrag60{key: key, target: i}
			}
			drag.dy += dy
			drag.target = min(len(a.islandDraft.order)-1, max(0, i+int(math.Round(float64(drag.dy/rowH)))))
			handle.Cursor(ui.CursorGrabbing)
		} else if drag.key == key {
			a.moveIslandModule60(i, drag.target)
			*drag = islandModuleDrag60{}
			c.AnimationFrame()
		}
		if drag.key != "" && drag.target == i {
			ui.Box(c).Absolute().Left(x + 44).Top(cursor + 2).Width(w - 66).Height(rowH - 4).Radius(8).Background(Col(t.rowActive)).IgnoreInput(true)
		} else if i > 0 {
			rule60(c, t, x+22, cursor, w-44)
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
		label60(c, label[0], x+46, cursor+10, 13, t.text, 500, w-138)
		label60(c, label[1], x+46, cursor+31, 12, t.secondary, 400, w-138)
		if islandModuleHasNativeToggle60(key) {
			on := a.islandDraft.modules[key]
			toggle60(c.Key("island-module-toggle-"+key), t, x+w-62, cursor+18, on, func() {
				a.islandDraft.modules[key] = !on
				a.islandDraft.dirty = true
			}).Label(label[0])
		} else {
			chip60(c, t, "核心常驻", x+w-88, cursor+19, 66, 22, t.blue, false)
		}
	}
}

type islandModuleDrag60 struct {
	key    string
	dy     float32
	target int
}

func (a *App) moveIslandModule60(from, to int) {
	order := a.islandDraft.order
	if from == to || from < 0 || to < 0 || from >= len(order) || to >= len(order) {
		return
	}
	key := order[from]
	order = append([]string{}, order...)
	if from < to {
		copy(order[from:to], order[from+1:to+1])
	} else {
		copy(order[to+1:from+1], order[to:from])
	}
	order[to] = key
	a.islandDraft.order = order
	a.islandDraft.dirty = true
}

// ---------------------------------------------------------------------------
// Apply / reset

func (a *App) applyIsland60() {
	a.ensureIslandDraft60()
	// An unrelated Apply must not push stale values over a native edit that
	// arrived since the page opened. Untouched fields follow the latest snapshot;
	// user edits in this draft still win.
	a.syncIslandNative60(&a.islandDraft)
	d := a.islandDraft
	d.modules = maps.Clone(d.modules)
	d.order = slices.Clone(d.order)
	size := "Classic"
	if d.sizeMode == "mini" {
		size = "Mini"
	}
	updates := []islandNativeUpdate60{
		{"IslandSizeMode", "岛屿形态", size},
		{"HideIslandWhenFullscreen", "全屏隐藏", d.hideFullscreen},
		{"DeviceRemindersEnabled", "设备提醒", d.modules["devices"]},
		{"VerificationCodeEnabled", "验证码", d.modules["verification"]},
		{"MotionRadius", "展开圆角", d.cornerRadius},
		{"IslandModuleOrder", "上岛模块排序", d.order},
		{"IslandTopGap", "顶部悬空距", d.topGap},
		{"IslandDualSatellite", "双活分离卫星岛", d.dualSatellite},
	}
	quotaSettings, sendQuota, quotaFailure := a.quotaApply60(d)
	preFailures := []string{}
	if quotaFailure != "" {
		preFailures = append(preFailures, quotaFailure)
	}

	var localErr error
	if a.Data != "" {
		saved := prefs.IslandEditor{
			TopGap:               d.topGap,
			ExpandedCornerRadius: d.cornerRadius,
			DualSatellite:        d.dualSatellite,
			ModuleOrder:          d.order,
			ModuleVisibility:     d.modules,
		}
		localErr = prefs.SaveIslandEditor(filepath.Join(a.Data, "island-editor.json"), saved)
	}
	a.islandDraft.dirty = false

	if a.onRequest != nil {
		failures, applied := a.sendIslandApply60(updates, quotaSettings, sendQuota, preFailures)
		a.finishIslandApply60(failures, applied, d, localErr)
		return
	}
	if a.onCommand != nil {
		// Headless tests can capture the intended writes but cannot acknowledge
		// them; never claim the island applied them.
		for _, update := range updates {
			a.onCommand("update", map[string]any{"key": update.key, "value": update.value})
		}
		if sendQuota {
			a.onCommand("aiQuotaConfigure", quotaSettings)
		}
		toast := "设置请求已发送"
		if quotaFailure != "" {
			toast = "设置请求已发送；" + quotaFailure
		}
		a.pushToast(toast)
		return
	}
	a.startAsync(func() {
		failures, applied := a.sendIslandApply60(updates, quotaSettings, sendQuota, preFailures)
		a.applyAsync(func() { a.finishIslandApply60(failures, applied, d, localErr) })
	}, func(any) {
		failures := append([]string{}, preFailures...)
		failures = append(failures, "应用设置时发生内部异常")
		a.finishIslandApply60(failures, nil, d, localErr)
	})
}

// quotaApply60 builds an identity-preserving quota payload only when the
// combined AI row actually changed. The native side treats a missing fiveHour,
// weekly or relayCurrency value as a reset, so an absent or incomplete snapshot
// is reported as unsubmitted instead of inventing defaults.
func (a *App) quotaApply60(d islandDraft60) (map[string]any, bool, string) {
	if d.modules["quota"] == d.native.quotaEnabled {
		return nil, false, ""
	}
	if !d.native.quotaKnown {
		return nil, false, "AI 额度（缺少当前设置快照，未提交）"
	}
	quota, ok := a.State["aiQuota"].(map[string]any)
	if !ok {
		return nil, false, "AI 额度（缺少当前设置快照，未提交）"
	}
	qs, ok := quota["settings"].(map[string]any)
	if !ok {
		return nil, false, "AI 额度（缺少当前设置快照，未提交）"
	}
	fiveHour, okFive := stateFloat(qs, "fiveHour")
	weekly, okWeekly := stateFloat(qs, "weekly")
	currency := stateString(qs, "", "relayCurrency")
	if !okFive || !okWeekly || currency == "" {
		return nil, false, "AI 额度（当前设置快照不完整，未提交）"
	}
	return map[string]any{
		"enabled":       d.modules["quota"],
		"fiveHour":      int(fiveHour),
		"weekly":        int(weekly),
		"relayCurrency": currency,
	}, true, ""
}

func (a *App) requestIsland60(name string, value any) (map[string]any, error) {
	if a.onRequest != nil {
		return a.onRequest(name, value)
	}
	return a.requestIslandAsync(name, value)
}

func (a *App) sendIslandApply60(updates []islandNativeUpdate60, quotaSettings map[string]any, sendQuota bool, preFailures []string) ([]string, map[string]bool) {
	failures := append([]string{}, preFailures...)
	applied := map[string]bool{}
	for _, update := range updates {
		reply, err := a.requestIsland60("update", map[string]any{"key": update.key, "value": update.value})
		if err != nil {
			failures = append(failures, update.label+"（"+err.Error()+"）")
		} else if reply["success"] != true {
			failures = append(failures, update.label)
		} else {
			applied[update.key] = true
		}
	}
	if !sendQuota {
		return failures, applied
	}
	reply, err := a.requestIsland60("aiQuotaConfigure", quotaSettings)
	if err != nil {
		failures = append(failures, "AI 额度（"+err.Error()+"）")
	} else if reply["success"] != true {
		failures = append(failures, "AI 额度")
	} else {
		applied["aiQuotaConfigure"] = true
	}
	return failures, applied
}

// confirmIslandNative60 advances the baseline only for fields whose write was
// explicitly acknowledged. A failed or fire-and-forget write must not pretend
// the native value changed; the baseline would then hide the next real snapshot
// edit as if it were a user draft.
func (a *App) confirmIslandNative60(applied map[string]bool, sent islandDraft60) {
	if len(applied) == 0 {
		return
	}
	d := a.islandDraft
	if applied["IslandModuleOrder"] {
		d.native.order = sent.order
	}
	if applied["IslandTopGap"] {
		d.native.topGap, d.native.gapKnown = sent.topGap, true
	}
	if applied["IslandDualSatellite"] {
		d.native.dualSatellite, d.native.dualKnown = sent.dualSatellite, true
	}
	if applied["IslandSizeMode"] {
		d.native.sizeMode, d.native.sizeKnown = sent.sizeMode, true
	}
	if applied["HideIslandWhenFullscreen"] {
		d.native.hideFullscreen, d.native.hideKnown = sent.hideFullscreen, true
	}
	if applied["MotionRadius"] {
		d.native.cornerRadius, d.native.radiusKnown = sent.cornerRadius, true
	}
	if applied["DeviceRemindersEnabled"] {
		d.native.devices, d.native.devicesKnown = sent.modules["devices"], true
	}
	if applied["VerificationCodeEnabled"] {
		d.native.verification, d.native.verificationKnown = sent.modules["verification"], true
	}
	if applied["aiQuotaConfigure"] {
		d.native.quotaEnabled, d.native.quotaKnown = sent.modules["quota"], true
	}
	a.islandDraft = d
}

func (a *App) finishIslandApply60(failures []string, applied map[string]bool, sent islandDraft60, localErr error) {
	a.confirmIslandNative60(applied, sent)
	if len(failures) > 0 || localErr != nil {
		a.islandDraft.dirty = true
	}
	switch {
	case len(failures) == 0 && localErr == nil:
		a.pushToast("原生设置已应用")
	case len(failures) == 0:
		a.pushToast("原生设置已应用；本地预览保存失败：" + localErr.Error())
	case localErr == nil:
		a.pushToast("部分原生设置未应用：" + strings.Join(failures, "、") + "；本地预览已保存")
	default:
		a.pushToast("部分原生设置未应用：" + strings.Join(failures, "、") + "；本地预览保存失败：" + localErr.Error())
	}
}
