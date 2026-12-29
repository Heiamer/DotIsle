package ui

import (
	"image"
	"time"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// 每次最多一个请求。主线程只更新同一张位图，暂停时配置不变就复用最后一帧。
type motionFrames60 struct {
	nativeIslandPreview60
	active   bool
	material string
	radius   float32
	target   string
}

func (m *motionFrames60) reset() {
	m.stopTimer()
	*m = motionFrames60{nativeIslandPreview60: nativeIslandPreview60{epoch: m.epoch + 1}}
}

func (m *motionFrames60) schedule(a *App, due time.Time) {
	if m.cancel != nil && !due.Before(m.due) {
		return
	}
	m.stopTimer()
	m.due = due
	epoch := m.epoch
	m.cancel = ui.Current().After(due.Sub(ui.Current().Now()), func() {
		if m.epoch == epoch {
			m.cancel = nil
			a.requestRebuild()
		}
	})
}

func (a *App) requestMotionFrame60(phase float64, fx [3]bool, line, word string, layers lyricLayers60, material string, follow bool) {
	m := &a.musicStage
	st := &m.native
	if !a.centerVisible || stateBool(a.State, "sessionLocked") || a.islandSuppressedByFullscreen() {
		if st.active {
			st.reset()
		}
		return
	}
	st.active = true
	mode := 2 * boolInt(m.expandedDemo)
	options := map[string]any{"motionStage": true, "mode": mode, "material": material, "follow": follow, "plain": m.plain, "LyricTransition": line, "LyricWordMotion": word}
	for i, opt := range musicOptions60 {
		options[opt.key] = fx[i]
	}
	for i, opt := range lyricLayerOptions60 {
		options[opt.key] = layers[i]
	}
	if !follow && !m.playing {
		options["seconds"] = phase * stageDuration60.Seconds()
	}
	var track any
	if follow {
		track = []any{a.State["title"], a.State["artist"], a.State["coverVersion"], a.State["isPlaying"], a.State["currentLine"]}
		if !stateBool(a.State, "media", "playing") {
			options["seconds"] = a.State["position"]
		}
	}
	key := layoutJSON([]any{options, track, a.musicPreviewAppearance(), a.pref("CapsuleCornerRadius"), a.pref("MusicCustomLayout"), a.pref("CompactWidth"), a.pref("AutoCompactMaxWidth"), a.pref("AutoCompactWidth")})
	st.target = key
	if st.pending {
		return
	}
	playing := m.playing || (follow && stateBool(a.State, "media", "playing"))
	interval := time.Second / 15
	if m.expandedDemo {
		interval = time.Second / 10
	}
	if st.key == key {
		if !playing && st.frame != nil && st.err == "" {
			st.stopTimer()
			return
		}
		if st.err != "" {
			interval = 750 * time.Millisecond
		}
		due := st.at.Add(interval)
		if time.Now().Before(due) {
			st.schedule(a, due)
			return
		}
	}
	st.stopTimer()
	st.pending, st.at = true, time.Now()
	if playing {
		st.schedule(a, st.at.Add(interval))
	}
	epoch := st.epoch
	// 仅在示例模式（!follow）下传入示例播放秒数，避免覆写跟随真实播放器的暂停/实时进度。
	if !follow {
		options["seconds"] = phase * stageDuration60.Seconds()
	}
	finish := func(frame *layoutPreviewFrame, img image.Image, radius float32, message string) {
		if epoch != st.epoch {
			return
		}
		st.pending = false
		if !a.centerVisible || !a.Connected || a.Page != PageIsland60 || a.islandBaseTab != islandMotionStage60 {
			return
		}
		if key != st.target {
			a.requestRebuild()
			return
		}
		if frame == nil {
			st.failed(mode, key, message)
			a.requestRebuild()
			return
		}
		same := st.frame != nil && st.frame.Width == frame.Width && st.frame.Height == frame.Height && st.radius == radius && st.material == material && st.key == key && st.err == ""
		if st.frame != nil && st.frame.Bitmap != nil {
			frame.Bitmap = st.frame.Bitmap
			frame.Bitmap.Update(img)
		} else {
			frame.Bitmap = ui.NewBitmap(img)
		}
		st.frame, st.radius, st.material = frame, radius, material
		st.key, st.mode, st.err, st.misses = key, mode, "", 0
		if !same || (playing && st.cancel == nil) {
			a.requestRebuild()
		}
	}
	a.startAsync(func() {
		reply, err := a.requestIsland60("islandPreview", options)
		var frame *layoutPreviewFrame
		var img image.Image
		if err == nil {
			frame, img, err = decodeLayoutPreview(reply)
		}
		radius, _ := reply["radius"].(float64)
		message := ""
		if err != nil {
			message = err.Error()
		} else if radius <= 0 || frame.Padding <= 0 {
			frame = nil
			message = "请使用配套版本的灵动岛内核"
		}
		a.applyAsyncQuiet(func() { finish(frame, img, float32(radius), message) })
	}, func(any) { finish(nil, nil, 0, "原生动效预演暂时不可用") })
}

func (a *App) drawMotionFrame60(w, h float32, backdrop *stageBackdropPair60) {
	st := &a.musicStage.native
	frame := st.frame
	if frame == nil {
		message := st.err
		if !st.active {
			message = "预演已暂停"
		} else if message == "" {
			message = "正在读取原生画面…"
		}
		centered60(message, 12, h/2-14, w-24, 28, 13, 0xffffff, 500).IgnoreInput(true)
		return
	}
	width, height, pad := float32(frame.Width), float32(frame.Height), float32(frame.Padding)
	maxZoom := float32(1.12)
	if height <= 42 {
		maxZoom = 1.75
	}
	scale := min(maxZoom, (w-16)/(width+2*pad), (h-36)/(height+2*pad))
	cx, cy := (w-width*scale)/2, (h-height*scale)/2+16
	radius := st.radius * scale
	target := ui.ButtonBase().Key("stage-shape").Label("切换灵动岛形态").Style(s.Position(s.Absolute), s.Left(cx), s.Top(cy), s.Width(width*scale), s.Height(height*scale), s.Radius(radius), s.Cursor(s.CursorPointer), s.Background(s.Transparent), s.Shadow(s.BoxShadow{Y: 8, Blur: 22, Spread: -4, Color: AlphaCol(0, .36)}))
	target.OnClick(func() { a.musicStage.expandedDemo = !a.musicStage.expandedDemo; a.requestRebuild() })
	material := st.material
	target.Draw(func(p *ui.Painter, r ui.Rect) {
		// 仅凝光视效在动效预演画布中穿透底层模糊壁纸；云母材质已由原生内核直采壁纸合成不透明云母面
		if material == "LiquidGlass" && backdrop != nil && backdrop.blur != nil {
			p.Clip(r, radius, func() { p.Image(backdrop.blur, ui.Rect{X: r.X - cx, Y: r.Y - cy, W: w, H: h}, ui.Cover) })
		}
	})
	pad *= scale
	ui.Image(frame.Bitmap).Fit(ui.Contain).Style(s.Position(s.Absolute), s.Left(cx-pad), s.Top(cy-pad), s.Width(width*scale+2*pad), s.Height(height*scale+2*pad)).IgnoreInput(true)
}
