// E — DotIsle 1.0 island style and layout editor. The preview is a real MyGo
// render of the live island state and the pending draft; unsupported native
// fields are stored in the Go center's local island-editor preferences and the
// seam is recorded for the coordinator instead of editing Rust.
package ui

import (
	"dotisle/settings/i18n"
	"image"
	"maps"
	"math"
	"path/filepath"
	"slices"
	"strings"
	"time"

	"dotisle/settings/diagnostics"
	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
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
	"music":        {tr(i18n.KeyUiIsland60768d60e4), tr(i18n.KeyUiIsland604a89824c)},
	"devices":      {tr(i18n.KeyUiIsland60C2934f79), tr(i18n.KeyUiIsland6060018aa8)},
	"verification": {tr(i18n.KeyUiIsland6054000414), tr(i18n.KeyUiIsland6070f6fbb7)},
	"focus":        {tr(i18n.KeyUiIsland60B4e3b20f), tr(i18n.KeyUiIsland60Cbcf1f7f)},
	"quota":        {tr(i18n.KeyUiIsland60A21eb6f8), tr(i18n.KeyUiIsland608a21bc75)},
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

// ---------------------------------------------------------------------------
// Live preview

func (a *App) islandPreviewCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "monitor", tr(i18n.KeyUiIsland60F95aacf3), x, y, w)
	segmented60(t, []string{tr(i18n.KeyUiIsland605d581564), tr(i18n.KeyUiIsland60547c0f3f), tr(i18n.KeyUiIsland60B0e24833)}, x+w-174, y+8, 162, 30, a.islandPreview60, func(i int) {
		a.islandPreview60 = i
	})
	state := &a.nativeIslandPreview60
	hidden := a.State["sessionLocked"] == true || a.islandSuppressedByFullscreen() || a.State["islandEnabled"] == false
	if !a.Connected || hidden {
		state.reset()
	} else {
		a.requestIslandPreview60()
	}
	areaX, areaY, areaW, areaH := x+12, top+12, w-24, h-46-24
	previewBackdrop := ui.Box().Style(s.Position(s.Absolute), s.Left(areaX), s.Top(areaY), s.Width(areaW), s.Height(areaH), s.Radius(themes.RadiusInset60), s.Overflow(s.Clip)).IgnoreInput(true)
	previewBackdrop.Draw(func(p *ui.Painter, r ui.Rect) {
		p.Clip(r, themes.RadiusInset60, func() {
			if pair := getStageBackdrop60(false); pair != nil && pair.sharp != nil {
				p.Image(pair.sharp, r, ui.Cover)
				return
			}
			p.FillGradient(r, ui.LinearGradient{Angle: 155, Stops: []ui.GradientStop{
				{At: 0, Color: Col(0x1E2542)},
				{At: 0.52, Color: Col(0x3B325E)},
				{At: 1, Color: Col(0x63456E)},
			}}, 0)
		})
	})
	if a.Connected && state.frame != nil && state.mode == a.islandPreview60 {
		ui.Image(state.frame.Bitmap).Fit(ui.Contain).Style(s.Position(s.Absolute), s.Left(areaX+6), s.Top(areaY+6), s.Width(areaW-12), s.Height(areaH-12)).IgnoreInput(true)
		return
	}
	message := tr(i18n.KeyUiIsland605da2cb76)
	if a.Connected {
		message = tr(i18n.KeyUiIsland60D280bad1)
		if hidden {
			message = tr(i18n.KeyUiIsland607b91058d)
		} else if state.mode == a.islandPreview60 && state.err != "" {
			message = state.err
		}
	}
	centered60(message, areaX+12, areaY, areaW-24, areaH, 13, 0xF4F4F5, 400).IgnoreInput(true)
}

type nativeIslandPreview60 struct {
	mode    int
	key     string
	pending bool
	at      time.Time
	frame   *layoutPreviewFrame
	err     string
	cancel  func()
	due     time.Time
	epoch   uint64
	misses  int
}

func (s *nativeIslandPreview60) stopTimer() {
	if s.cancel != nil {
		s.cancel()
		s.cancel = nil
	}
}

func (s *nativeIslandPreview60) reset() {
	s.stopTimer()
	*s = nativeIslandPreview60{epoch: s.epoch + 1}
}

// Only bridge short gaps for the same mode. A permanent failure must surface,
// and a frame from a different preview must never acquire the new mode label.
func (s *nativeIslandPreview60) failed(mode int, key, message string) {
	s.misses++
	if s.mode != mode || s.misses >= 3 {
		s.frame = nil
	}
	s.mode, s.key, s.err = mode, key, message
	s.at = time.Now()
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

func (a *App) requestIslandPreview60() {
	c := ui.Current()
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
	if state.key == key && state.frame != nil && static && state.err == "" {
		state.stopTimer()
		return
	}
	interval := 350 * time.Millisecond
	if state.key == key {
		interval = 2 * time.Second
	}
	epoch := state.epoch
	due := state.at.Add(interval)
	if remaining := time.Until(due); remaining > 0 && state.mode == mode {
		if state.cancel == nil || !due.Equal(state.due) {
			state.stopTimer()
			state.due = due
			state.cancel = c.After(remaining, func() {
				if state.epoch == epoch && state.due.Equal(due) {
					state.cancel = nil
					if a.Page == PageIsland60 && a.Connected && a.centerVisible {
						a.requestRebuild()
					}
				}
			})
		}
		return
	}
	state.stopTimer()
	state.pending, state.at = true, time.Now()
	a.startAsync(func() {
		reply, err := a.requestIsland60("islandPreview", options)
		var frame *layoutPreviewFrame
		var img image.Image
		if err == nil {
			frame, img, err = decodeLayoutPreview(reply)
		}
		a.applyAsync(func() {
			if epoch != state.epoch {
				return
			}
			state.pending = false
			if a.Page != PageIsland60 || !a.Connected || !a.centerVisible || a.islandPreview60 != mode {
				return
			}
			if err != nil {
				state.failed(mode, key, err.Error())
				return
			}
			frame.Bitmap = ui.NewBitmap(img)
			state.mode, state.key, state.misses = mode, key, 0
			state.frame, state.err = frame, ""
		})
	}, func(any) {
		if epoch != state.epoch {
			return
		}
		state.pending = false
		if a.islandPreview60 == mode {
			state.failed(mode, key, tr(i18n.KeyUiIsland602ebfb88d))
		}
	})
}

// ---------------------------------------------------------------------------
// 外观与几何 / 上岛模块

var slider60Signals = map[string]*ui.Signal[float64]{}

// slider60 按 §2.5 规格渲染滑块：bg.inset 轨道 + accent 填充 + 18px 白色带投影圆钮。
func slider60(t *tokens60, label string, x, y, w, h float32, value, minV, maxV float64, onCommit func(float64)) {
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
	if !st.held && (!st.saw || st.commit != fracOf(value)) {
		st.commit = fracOf(value)
		st.saw = true
		st.frac = fracOf(value)
	}
	fracSig := slider60Signals[label]
	if fracSig == nil {
		fracSig = ui.NewSignal(st.frac)
		slider60Signals[label] = fracSig
	} else if !st.held && fracSig.Peek() != st.frac {
		fracSig.Set(st.frac)
	}
	knob := ui.SliderBase(fracSig, 0, 1).Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h)).
		Label(label).FocusRing(false)
	knob.OnPointer(func(ev ui.PointerEvent) {
		if ev.Button != 0 {
			return
		}
		switch ev.Kind {
		case ui.PointerPress:
			st.held = true
			st.commit = fracOf(value)
			st.saw = true
		case ui.PointerRelease, ui.PointerCancel:
			if st.held {
				st.held = false
				st.frac = clamp01(fracSig.Peek())
				if onCommit != nil {
					onCommit(minV + st.frac*(maxV-minV))
				}
				st.commit = st.frac
				st.saw = true
			}
		}
	})
	knob.OnChange(func() {
		st.frac = clamp01(fracSig.Peek())
		if !st.held {
			if onCommit != nil {
				onCommit(minV + st.frac*(maxV-minV))
			}
			st.commit = st.frac
			st.saw = true
		}
	})
	st.prev = st.frac
	st.hadPrev = true
	knob.Children(func() {
		// Quiet Desktop Craft 桌面精致滑块：4px 细腻轨道 + 主题色填充 + 14px 带描边圆柄
		const trackH float32 = 4
		const thumbSize float32 = 14
		trackY := (h - trackH) / 2
		trackBox := ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(trackY), s.Width(w), s.Height(trackH), s.Radius(trackH/2), s.Background(Col(t.control))).IgnoreInput(true)
		if t.highContrast {
			trackBox.Style(s.BorderWidth(1), s.BorderColor(Col(t.border)))
		}
		usableW := max(float32(0), w-thumbSize)
		ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(trackY), s.Width(func() float32 {
			return min(w, float32(fracSig.Get())*usableW+thumbSize/2)
		}), s.Height(trackH), s.Radius(trackH/2), s.Background(Col(t.blue))).IgnoreInput(true)
		knobDot := ui.Box().Style(s.Position(s.Absolute), s.Left(func() float32 {
			return float32(fracSig.Get()) * usableW
		}), s.Top((h-thumbSize)/2), s.Width(thumbSize), s.Height(thumbSize), s.Radius(thumbSize/2), s.Background(Col(0xFFFFFF)), s.BorderWidth(2), s.BorderColor(Col(t.blue))).IgnoreInput(true)
		if t.highContrast {
			knobDot.Style(s.Background(Col(t.onBlue))).Style(s.BorderWidth(2), s.BorderColor(Col(t.border)))
		} else if !t.dark {
			knobDot.Style(s.Shadow(s.BoxShadow{X: 0, Y: 1, Blur: 3, Spread: 0, Color: AlphaCol(0x000000, .20)}))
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

func (a *App) islandModules60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, themes.RadiusCard60)
	heading60(tr(i18n.KeyUiIsland60287d9293), x+22, y+18, 15, t.text, 180)
	const rowH float32 = 60
	drag := &a.islandModuleDrag60
	for i, key := range a.islandDraft.order {
		idx := i
		modKey := key
		label := islandModuleLabels60[key]
		cursor := y + 52 + float32(i)*rowH
		handle := ui.ButtonBase().Key("island-module-handle-"+key).Style(s.Position(s.Absolute), s.Left(x+16), s.Top(cursor+12), s.Width(24), s.Height(36), s.Radius(6), s.Cursor(s.CursorGrab)).Label(tr(i18n.KeyUiIsland2087c702fd) + label[0] + tr(i18n.KeyUiIsland2020ee03ce))
		var startY float32
		handle.OnPointer(func(ev ui.PointerEvent) {
			switch ev.Kind {
			case ui.PointerPress:
				if ev.Button != 0 {
					return
				}
				*drag = islandModuleDrag60{key: modKey, target: idx}
				startY = ev.Window.Y
				a.requestRebuild()
			case ui.PointerMove:
				if drag.key != modKey {
					return
				}
				drag.dy = ev.Window.Y - startY
				nextTarget := min(len(a.islandDraft.order)-1, max(0, idx+int(math.Round(float64(drag.dy/rowH)))))
				if nextTarget != drag.target {
					drag.target = nextTarget
					a.requestRebuild()
				}
			case ui.PointerRelease:
				if drag.key == modKey {
					a.moveIslandModule60(idx, drag.target)
					*drag = islandModuleDrag60{}
					a.requestRebuild()
				}
			case ui.PointerCancel:
				if drag.key == modKey {
					*drag = islandModuleDrag60{}
					a.requestRebuild()
				}
			}
		})
		if drag.key != "" && drag.target == i {
			ui.Box().Style(s.Position(s.Absolute), s.Left(x+44), s.Top(cursor+2), s.Width(w-66), s.Height(rowH-4), s.Radius(8), s.Background(Col(t.rowActive))).IgnoreInput(true)
		} else if i > 0 {
			rule60(t, x+22, cursor, w-44)
		}
		dotColor := t.muted
		if drag.key == key {
			handle.Style(s.Background(Col(t.rowActive)), s.Cursor(s.CursorGrabbing))
			dotColor = t.blue
		} else {
			handle.Style(s.Hover(s.Background(Col(t.rowActive))))
		}
		handle.Children(func() {
			for col := 0; col < 2; col++ {
				for row := 0; row < 3; row++ {
					ui.Box().Style(s.Position(s.Absolute), s.Left(8+float32(col)*5), s.Top(10+float32(row)*6.5), s.Width(2.5), s.Height(2.5), s.Radius(1.25), s.Background(Col(dotColor))).IgnoreInput(true)
				}
			}
		})
		label60(label[0], x+46, cursor+10, 13, t.text, 500, w-138)
		label60(label[1], x+46, cursor+31, 12, t.secondary, 400, w-138)
		if islandModuleHasNativeToggle60(key) {
			on := a.islandDraft.modules[key]
			toggle60(t, x+w-62, cursor+18, on, func() {
				a.islandDraft.modules[key] = !on
				a.islandDraft.dirty = true
			}).Label(label[0])
		} else {
			chip60(t, tr(i18n.KeyUiIsland20C1810cf9), x+w-88, cursor+19, 66, 22, t.blue, false)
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
		{"IslandSizeMode", tr(i18n.KeyUiIsland60E90cb014), size},
		{"HideIslandWhenFullscreen", tr(i18n.KeyUiIsland60C17e5b3d), d.hideFullscreen},
		{"DeviceRemindersEnabled", tr(i18n.KeyUiIsland601718ca38), d.modules["devices"]},
		{"VerificationCodeEnabled", tr(i18n.KeyUiExtensions203e3d59a2), d.modules["verification"]},
		{"MotionRadius", tr(i18n.KeyUiIsland603806e905), d.cornerRadius},
		{"IslandModuleOrder", tr(i18n.KeyUiIsland603df91070), d.order},
		{"IslandTopGap", tr(i18n.KeyUiIsland200b09919d), d.topGap},
		{"IslandDualSatellite", tr(i18n.KeyUiIsland60E53dcdfb), d.dualSatellite},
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
		toast := tr(i18n.KeyUiIsland60A2fd86ca)
		if quotaFailure != "" {
			toast = tr(i18n.KeyUiIsland60914fb361) + quotaFailure
		}
		a.pushToast(toast)
		return
	}
	if !a.Connected {
		if a.Data == "" {
			a.pushToast(tr(i18n.KeyUiIsland60OfflineNoDataDir))
			return
		}
		settingsPath := filepath.Join(a.Data, "settings.json")
		if err := prefs.CheckWritable(settingsPath); err != nil {
			a.RecordRuntimeError(diagnostics.CategoryPrefs, "SETTINGS_READONLY_BLOCKED", err.Error(), "applyIsland60")
			a.SyncPrefsDiagnostics()
			a.pushToast(tr(i18n.KeyUiRootF495083a) + err.Error())
			return
		}
		settings, err := prefs.LoadSettingsMap(a.Data)
		if err != nil {
			a.RecordRuntimeError(diagnostics.CategoryPrefs, "SETTINGS_CORRUPT_BLOCKED", err.Error(), "applyIsland60")
			a.SyncPrefsDiagnostics()
			a.pushToast(tr(i18n.KeyUiRootF495083a) + err.Error())
			return
		}
		if a.PrefsReadOnly {
			msg := tr(i18n.KeyUiBackground121037be)
			if a.PrefsLoadErr != nil {
				msg = a.PrefsLoadErr.Error()
			}
			a.RecordRuntimeError(diagnostics.CategoryPrefs, "PREFS_READONLY_BLOCKED", msg, "applyIsland60")
			a.SyncPrefsDiagnostics()
			a.pushToast(tr(i18n.KeyUiRootF495083a) + msg)
			return
		}
		for _, update := range updates {
			settings = prefs.ApplyPartialSettingUpdate(settings, update.key, update.value)
		}
		synced := prefs.SyncSettingsToPreferences(settings, a.Prefs)
		if err := prefs.SaveSyncedDualStore(a.Data, synced, settings); err != nil {
			a.RecordRuntimeError(diagnostics.CategoryPrefs, "SETTINGS_SAVE_FAILED", err.Error(), "applyIsland60")
			a.SyncPrefsDiagnostics()
			a.pushToast(tr(i18n.KeyUiRootF495083a) + err.Error())
			return
		}
		a.setStateSettings(settings)
		a.Prefs = synced
		a.SyncPrefsDiagnostics()
		toast := tr(i18n.KeyUiIsland60SavedOffline)
		if localErr != nil {
			toast += tr(i18n.KeyUiIsland60LocalDraftSaveFailedPrefix) + localErr.Error() + ")"
		}
		if sendQuota || quotaFailure != "" {
			toast += tr(i18n.KeyUiIsland60AiQuotaRequiresOnlineSuffix)
		}
		a.pushToast(toast)
		return
	}
	a.startAsync(func() {
		failures, applied := a.sendIslandApply60(updates, quotaSettings, sendQuota, preFailures)
		a.applyAsync(func() { a.finishIslandApply60(failures, applied, d, localErr) })
	}, func(any) {
		failures := append([]string{}, preFailures...)
		failures = append(failures, tr(i18n.KeyUiIsland6088a52f77))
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
		return nil, false, tr(i18n.KeyUiIsland60Ada61ebd)
	}
	quota, ok := a.State["aiQuota"].(map[string]any)
	if !ok {
		return nil, false, tr(i18n.KeyUiIsland60Ada61ebd)
	}
	qs, ok := quota["settings"].(map[string]any)
	if !ok {
		return nil, false, tr(i18n.KeyUiIsland60Ada61ebd)
	}
	fiveHour, okFive := stateFloat(qs, "fiveHour")
	weekly, okWeekly := stateFloat(qs, "weekly")
	currency := stateString(qs, "", "relayCurrency")
	if !okFive || !okWeekly || currency == "" {
		return nil, false, tr(i18n.KeyUiIsland60F22c67e7)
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
		failures = append(failures, tr(i18n.KeyUiIsland60771ab2d1)+err.Error()+"）")
	} else if reply["success"] != true {
		failures = append(failures, tr(i18n.KeyWidgetQuotaTitle))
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
		a.pushToast(tr(i18n.KeyUiIsland60E9840b34))
	case len(failures) == 0:
		a.pushToast(tr(i18n.KeyUiIsland601a93b687) + localErr.Error())
	case localErr == nil:
		a.pushToast(tr(i18n.KeyUiIsland604fdbd1e9) + strings.Join(failures, "、") + tr(i18n.KeyUiIsland6021b33e1f))
	default:
		a.pushToast(tr(i18n.KeyUiIsland604fdbd1e9) + strings.Join(failures, "、") + tr(i18n.KeyUiIsland607d9c0fa0) + localErr.Error())
	}
}
