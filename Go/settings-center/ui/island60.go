// E — DotIsle 1.0 island style and layout editor. The preview is a real MyGo
// render of the live island state and the pending draft; unsupported native
// fields are stored in the Go center's local island-editor preferences and the
// seam is recorded for the coordinator instead of editing Rust.
package ui

import (
	"fmt"
	"image"
	"math"
	"os"
	"path/filepath"
	"strings"
	"sync"

	"dotisle/settings/island"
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
	sizeMode          string // "classic" or "mini"
	hideFullscreen    bool
	cornerRadius      float64
	devices           bool
	verification      bool
	quotaEnabled      bool
	sizeKnown         bool
	hideKnown         bool
	radiusKnown       bool
	devicesKnown      bool
	verificationKnown bool
	quotaKnown        bool
}

type islandDraft60 struct {
	loaded         bool
	dirty          bool
	sizeMode       string // "classic" = iPhone floating island, "mini" = mini capsule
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
		hideFullscreen: false,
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
	a.islandDraft = d
	if a.islandPreview60 == 0 {
		a.islandPreview60 = 1
	}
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
	Button60(c, t, "重置默认", right-210, 16, 96, 32, "重置默认", "", 1, true, func() {
		d := a.islandDraft
		d.sizeMode = "classic"
		d.topGap = 12
		d.cornerRadius = 38
		d.dualSatellite = true
		d.hideFullscreen = true
		d.modules = map[string]bool{"music": true, "devices": true, "verification": true, "focus": true, "quota": false}
		d.order = []string{"music", "devices", "verification", "focus", "quota"}
		d.dirty = true
		a.islandDraft = d
	})
	Button60(c, t, "应用更改", right-106, 16, 106, 32, "应用更改", "", 0, true, a.applyIsland60)
}

func (a *App) island60Page(c *ui.Context, x, y, w float32) float32 {
	a.ensureIslandDraft60()
	t := theme60(&a.Palette)
	previewH := float32(200)
	verticalGap := float32(16)
	columnGap := float32(16)
	lowerY := y + previewH + verticalGap
	lowerH := float32(404)
	leftW := (w - columnGap) * 572 / 948
	rightW := w - columnGap - leftW
	a.islandPreviewCard60(c, &t, x, y, w, previewH)
	a.islandAppearance60(c, &t, x, lowerY, leftW, lowerH)
	a.islandModules60(c, &t, x+leftW+columnGap, lowerY, rightW, lowerH)
	return lowerY + lowerH
}

// ---------------------------------------------------------------------------
// Live preview

var islandBackdropBmp60 = sync.OnceValue(func() *ui.Bitmap {
	root := assetsRoot()
	if root == "" {
		return nil
	}
	f, err := os.Open(filepath.Join(root, "DemoCover.png"))
	if err != nil {
		return nil
	}
	defer f.Close()
	src, _, err := image.Decode(f)
	if err != nil {
		return nil
	}
	w, h := fitWithin(src.Bounds().Dx(), src.Bounds().Dy(), 512, 512)
	pixels := scaledImage(src, w, h)
	// §6.4：DemoCover 海边暮色照片，高斯模糊 40
	return ui.NewBitmap(frosted(pixels, 40, 1))
})

func (a *App) islandPreviewCard60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	preview := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(themes.RadiusCard60).Clip()
	preview.Children(func() {
		if bmp := islandBackdropBmp60(); bmp != nil {
			ui.Image(c, bmp).Absolute().Left(0).Top(0).Width(w).Height(h).Fit(ui.Cover).IgnoreInput(true)
		} else {
			ui.Box(c).Absolute().Left(0).Top(0).Width(w).Height(h).Background(Col(t.inset)).IgnoreInput(true)
		}
		// §6.4：叠一层主题遮罩（浅色 rgba(245,246,248,0.35)，暗色 rgba(14,15,17,0.55)）
		veil := AlphaCol(0xF5F6F8, .35)
		if t.dark {
			veil = AlphaCol(0x0E0F11, .55)
		}
		ui.Box(c).Absolute().Left(0).Top(0).Width(w).Height(h).Background(veil).IgnoreInput(true)

		// 屏幕上沿参考线：预览顶部向下 24px 处 1px rgba(255,255,255,0.35)
		ui.Box(c).Absolute().Left(0).Top(24).Width(w).Height(1).Background(AlphaCol(0xFFFFFF, .35)).IgnoreInput(true)

		a.islandPreviewCapsule60(c, t, 0, 0, w)

		// 左下标签：预览（12/500，rgba(255,255,255,0.85)，rgba(0,0,0,0.25) 胶囊底）
		ui.Box(c).Absolute().Left(20).Top(h - 40).Width(52).Height(24).Radius(12).
			Background(AlphaCol(0x000000, .25)).IgnoreInput(true)
		centered60(c, "预览", 20, h-40, 52, 24, 12, 0xFFFFFF, 500).Opacity(.85).IgnoreInput(true)

		labels := []string{"收起", "双活", "展开"}
		segW := float32(176)
		sx := w - segW - 20
		sy := h - 42
		trackBg := AlphaCol(0x000000, .25)
		selBg := AlphaCol(0xFFFFFF, .92)
		if t.dark {
			trackBg = AlphaCol(0x000000, .42)
			selBg = AlphaCol(0x3A3B42, .94)
		}
		ui.Box(c).Absolute().Left(sx).Top(sy).Width(segW).Height(28).Radius(9).Background(trackBg).IgnoreInput(true)
		each := (segW - 4) / 3
		for i, label := range labels {
			btn := ui.ButtonBase(c).Absolute().Left(sx + 2 + float32(i)*each).Top(sy + 2).Width(each).Height(24).Radius(7).Label("预览" + label).Cursor(ui.CursorPointer)
			if i == a.islandPreview60 {
				btn.Background(selBg)
			}
			if btn.Clicked() {
				a.islandPreview60 = i
			}
			btn.Children(func() {
				ink := uint32(0xFFFFFF)
				if i == a.islandPreview60 && !t.dark {
					ink = 0x14171F
				}
				weight := 400
				if i == a.islandPreview60 {
					weight = 600
				}
				centered60(c, label, 0, 0, each, 24, 12, ink, weight)
			})
		}
	})
}

func (a *App) islandPreviewCapsule60(c *ui.Context, t *tokens60, x, y, w float32) {
	d := a.islandDraft
	// 屏幕上沿参考线底部位于 y+25；岛严格置于参考线下方 topGap 像素，随滑块实时上下移动
	top := y + 25 + float32(d.topGap)
	if a.islandPreview60 == 2 {
		cardW := min(float32(500), w-120)
		cardH := float32(100)
		cx := x + (w-cardW)/2
		cy := top
		ui.Box(c).Absolute().Left(cx).Top(cy).Width(cardW).Height(cardH).Radius(float32(d.cornerRadius)).
			Background(Col(0x090A0C)).Border(1, AlphaCol(0xFFFFFF, .12)).IgnoreInput(true)
		cover := float32(64)
		if bmp := a.coverBitmap(); bmp != nil {
			ui.Image(c, bmp).Absolute().Left(cx + 16).Top(cy + 18).Width(cover).Height(cover).Fit(ui.Cover).Radius(14)
		} else {
			ui.Box(c).Absolute().Left(cx + 16).Top(cy + 18).Width(cover).Height(cover).Radius(14).
				Background(Col(0x2A2B2F)).IgnoreInput(true)
		}
		textX := cx + 94
		textW := cardW - 120
		heading60(c, a.trackTitle(), textX, cy+16, 16, 0xFFFFFF, textW)
		label60(c, a.trackArtist(), textX, cy+38, 12, 0xA6A6A6, 400, textW)
		line := stateString(a.lyricFrame(), "把这一刻留给自己。", "currentLine")
		label60(c, line, textX, cy+58, 12, 0xE6E6E6, 400, textW)
		fraction, _ := a.mediaFraction()
		barW := cardW - 124
		ui.Box(c).Absolute().Left(textX).Top(cy + 82).Width(barW).Height(4).Radius(2).
			Background(AlphaCol(0xFFFFFF, .18)).IgnoreInput(true)
		ui.Box(c).Absolute().Left(textX).Top(cy + 82).Width(barW * float32(fraction)).Height(4).Radius(2).
			Background(Col(t.blue)).IgnoreInput(true)
		if d.modules["focus"] {
			a.satellite60(c, t, cx+cardW+10, cy+cardH/2-20, 40, timerSatelliteMinutes60(a))
		}
		return
	}
	if a.islandPreview60 == 0 {
		capsuleW, capsuleH := float32(250), float32(38)
		if d.sizeMode == "mini" {
			capsuleW, capsuleH = 184, 32
		}
		a.islandCapsuleBody60(c, t, x+(w-capsuleW)/2, top, capsuleW, capsuleH)
		return
	}
	capsuleW, capsuleH := float32(250), float32(38)
	if d.sizeMode == "mini" {
		capsuleW, capsuleH = 184, 32
	}
	satSize := float32(39)
	satGap := float32(10)
	cx := x + (w-capsuleW)/2
	if d.dualSatellite && d.modules["focus"] {
		groupW := capsuleW + satGap + satSize
		cx = x + (w-groupW)/2
	}
	a.islandCapsuleBody60(c, t, cx, top, capsuleW, capsuleH)
	if d.dualSatellite && d.modules["focus"] {
		a.satellite60(c, t, cx+capsuleW+satGap, top+capsuleH/2-satSize/2, satSize, timerSatelliteMinutes60(a))
	}
}

func (a *App) islandCapsuleBody60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	radius := float32(19)
	if w < 200 {
		radius = 16
	}
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(radius).Background(Col(0x090A0C)).
		Border(1, AlphaCol(0xFFFFFF, .14)).Shadow(0, 6, 16, 0, AlphaCol(0x000000, .28)).IgnoreInput(true)
	showMusic := a.islandDraft.modules["music"]
	cover := h - 8
	if showMusic {
		if bmp := a.coverBitmap(); bmp != nil {
			ui.Image(c, bmp).Absolute().Left(x + 4).Top(y + 4).Width(cover).Height(cover).Fit(ui.Cover).Radius(cover / 2)
		} else {
			ui.Box(c).Absolute().Left(x + 4).Top(y + 4).Width(cover).Height(cover).Radius(cover / 2).
				Background(Col(0x28292D)).IgnoreInput(true)
		}
		title := a.trackTitle()
		if artist := a.trackArtist(); artist != "" {
			title += " " + artist
		}
		heading60(c, title, x+12+cover, y+h/2-8, 12, 0xFFFFFF, w-cover-64)
		bars := []float32{.35, .8, .55, .95, .45}
		for i, amount := range bars {
			bh := float32(6) + amount*8
			ui.Box(c).Absolute().Left(x + w - 36 + float32(i)*4).Top(y + h/2 - bh/2).Width(2.4).Height(bh).Radius(1.2).
				Background(Col(0xFFCA78)).IgnoreInput(true)
		}
	} else {
		heading60(c, "点屿", x+14, y+h/2-9, 12, 0xFFFFFF, w-40)
	}
}

func (a *App) satellite60(c *ui.Context, t *tokens60, x, y, size float32, minutes int) {
	ui.Box(c).Absolute().Left(x).Top(y).Width(size).Height(size).Radius(size/2).Background(Col(0x090A0C)).
		Border(1, AlphaCol(0xFFFFFF, .14)).Shadow(0, 6, 16, 0, AlphaCol(0x000000, .28)).IgnoreInput(true)
	// §6.4：卫星环统一采用 sem.focus 连续单段圆弧（不再使用橙色分段点画）
	ring60(c, x+4, y+4, size-8, 3.2, .72, t.focus, 0x292929)
	centered60(c, fmt.Sprintf("%dm", minutes), x, y, size, size, 12, 0xFFFFFF, 600).IgnoreInput(true)
}

func timerSatelliteMinutes60(a *App) int {
	if timer, ok := a.currentGoTimer60(); ok {
		value := int(math.Ceil(float64(timer.remainingMs()) / 60000))
		if value > 0 {
			return value
		}
	}
	return deckMinutes
}

// ---------------------------------------------------------------------------
// 外观与几何 / 上岛模块

func (a *App) islandAppearance60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	card60(c, t, x, y, w, h, themes.RadiusCard60)
	heading60(c, "外观与几何", x+22, y+18, 15, t.text, 160)
	d := a.islandDraft

	// 严格按 §6.4 行高：形态 56、两条滑块各 72、两个开关行各 56
	curY := y + 48
	// 行 1：岛屿形态（高 56）
	label60(c, "岛屿形态", x+22, curY+8, 13, t.text, 500, 140)
	label60(c, "独立悬空在屏幕顶部下方", x+22, curY+28, 12, t.secondary, 400, 240)
	modes := []string{"iPhone 悬浮岛", "迷你胶囊"}
	selected := 0
	if d.sizeMode == "mini" {
		selected = 1
	}
	segmented60(c, t, modes, x+w-22-192, curY+12, 192, 32, selected, func(i int) {
		d := a.islandDraft
		if i == 1 {
			d.sizeMode = "mini"
		} else {
			d.sizeMode = "classic"
		}
		d.dirty = true
		a.islandDraft = d
	})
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
		trackY := (h - 4) / 2
		ui.Box(c).Absolute().Left(0).Top(trackY).Width(w).Height(4).Radius(2).Background(Col(t.inset)).IgnoreInput(true)
		ui.Box(c).Absolute().Left(0).Top(trackY).Width(w * float32(st.frac)).Height(4).Radius(2).Background(Col(t.blue)).IgnoreInput(true)
		kx := float32(st.frac) * (w - 18)
		knobDot := ui.Box(c).Absolute().Left(kx).Top((h - 18) / 2).Width(18).Height(18).Radius(9).Background(Col(0xFFFFFF)).IgnoreInput(true)
		knobDot.Border(1, AlphaCol(0x000000, .08))
		if !t.dark {
			knobDot.Shadow(0, 1, 4, 0, AlphaCol(0x111827, .18))
		}
	})
}

// ---------------------------------------------------------------------------
// 上岛模块可见性与拖拽排序

func (a *App) islandModules60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	card60(c, t, x, y, w, h, themes.RadiusCard60)
	heading60(c, "上岛模块", x+22, y+18, 15, t.text, 180)
	rowH := float32(60)
	cursor := y + 52
	d := a.islandDraft
	for i, key := range d.order {
		label := islandModuleLabels60[key]
		if i > 0 {
			rule60(c, t, x+22, cursor, w-44)
		}
		toggleY := cursor + 18
		handle := ui.ButtonBase(c).Absolute().Left(x + 16).Top(cursor + 12).Width(24).Height(36).Radius(6).Label("调整" + label[0] + "顺序").Cursor(ui.CursorPointer)
		dotColor := t.muted
		if handle.Hovered() {
			handle.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
			dotColor = t.secondary
		}
		handle.Children(func() {
			for col := 0; col < 2; col++ {
				for row := 0; row < 3; row++ {
					ui.Box(c).Absolute().Left(8 + float32(col)*5).Top(10 + float32(row)*6.5).Width(2.5).Height(2.5).Radius(1.25).
						Background(Col(dotColor)).IgnoreInput(true)
				}
			}
		})
		if _, dy, held := handle.Dragged(); held && math.Abs(float64(dy)) > float64(rowH)*.45 {
			target := i + 1
			if dy < 0 {
				target = i - 1
			}
			if target >= 0 && target < len(d.order) {
				d.order[i], d.order[target] = d.order[target], d.order[i]
				d.dirty = true
				a.islandDraft = d
				c.AnimationFrame()
			}
		}
		label60(c, label[0], x+46, cursor+10, 13, t.text, 500, w-118)
		label60(c, label[1], x+46, cursor+31, 12, t.secondary, 400, w-118)
		on := d.modules[key]
		toggle60(c, t, x+w-22-40, toggleY, on, func() {
			d := a.islandDraft
			d.modules[key] = !d.modules[key]
			d.dirty = true
			a.islandDraft = d
		})
		cursor += rowH
	}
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
	}
	// MotionGap only lifts the morph animation; the native hardware anchor uses
	// HARDWARE_TOP_INSET, so the top-gap control remains a local preview until a
	// real top-inset setting exists. TodoIslandEnabled is the todo-island
	// eligibility switch, not this page's focus/hydration row, so neither is sent.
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
	d.dirty = false
	a.islandDraft = d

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
		toast := "设置请求已发送；顶部悬空距、音乐/专注可见性、模块排序与卫星岛仅保存在控制中心预览"
		if quotaFailure != "" {
			toast = "设置请求已发送；" + quotaFailure + "；顶部悬空距、音乐/专注可见性、模块排序与卫星岛仅保存在控制中心预览"
		}
		a.pushToast(toast)
		return
	}
	a.startAsync(func() {
		failures, applied := a.sendIslandApply60(updates, quotaSettings, sendQuota, preFailures)
		a.applyAsync(func() { a.finishIslandApply60(failures, applied, d, localErr) })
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
	return island.Request(name, value)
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
	const previewOnly = "顶部悬空距、音乐/专注可见性、模块排序与卫星岛仅保存在控制中心预览"
	switch {
	case len(failures) == 0 && localErr == nil:
		a.pushToast("原生设置已应用；" + previewOnly)
	case len(failures) == 0:
		a.pushToast("原生设置已应用；本地预览保存失败：" + localErr.Error())
	case localErr == nil:
		a.pushToast("部分原生设置未应用：" + strings.Join(failures, "、") + "；本地预览已保存")
	default:
		a.pushToast("部分原生设置未应用：" + strings.Join(failures, "、") + "；本地预览保存失败：" + localErr.Error())
	}
}
