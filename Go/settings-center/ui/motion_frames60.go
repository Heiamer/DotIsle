package ui

import (
	"dotisle/settings/i18n"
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
	key := layoutJSON([]any{options, a.musicPreviewAppearance(), a.pref("CapsuleCornerRadius"), a.pref("MusicCustomLayout"), a.pref("CompactWidth"), a.pref("AutoCompactMaxWidth"), a.pref("AutoCompactWidth")})
	st.target = key
	if st.pending {
		return
	}
	if st.key == key {
		if !m.playing && !follow && st.frame != nil && st.err == "" {
			st.stopTimer()
			return
		}
		interval := time.Second / 30
		if follow && !stateBool(a.State, "media", "playing") {
			interval = 250 * time.Millisecond
		}
		if st.err != "" {
			interval = 750 * time.Millisecond
		}
		due := st.at.Add(interval)
		if remaining := time.Until(due); remaining > 0 {
			if st.cancel == nil || st.due != due {
				st.stopTimer()
				st.due = due
				st.cancel = ui.Current().After(remaining, func() { st.cancel = nil; a.requestRebuild() })
			}
			return
		}
	}
	st.stopTimer()
	st.pending, st.at = true, time.Now()
	epoch := st.epoch
	options["seconds"] = phase * stageDuration60.Seconds()
	finish := func(frame *layoutPreviewFrame, img image.Image, radius float32, message string) {
		if epoch != st.epoch {
			return
		}
		st.pending = false
		if key != st.target || !a.centerVisible || !a.Connected || a.Page != PageIsland60 || a.islandBaseTab != islandMotionStage60 {
			return
		}
		if frame == nil {
			st.failed(mode, key, message)
			return
		}
		if st.frame != nil && st.frame.Bitmap != nil {
			frame.Bitmap = st.frame.Bitmap
			frame.Bitmap.Update(img)
		} else {
			frame.Bitmap = ui.NewBitmap(img)
		}
		st.frame, st.radius, st.material = frame, radius, material
		st.key, st.mode, st.err, st.misses = key, mode, "", 0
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
			message = tr(i18n.KeyUiMotionFrames60889a9f3e)
		}
		a.applyAsync(func() { finish(frame, img, float32(radius), message) })
	}, func(any) { finish(nil, nil, 0, tr(i18n.KeyUiMotionFrames60Ca81d9a4)) })
}

func (a *App) drawMotionFrame60(w, h float32, backdrop *stageBackdropPair60) {
	st := &a.musicStage.native
	frame := st.frame
	if frame == nil {
		message := st.err
		if !st.active {
			message = tr(i18n.KeyUiMotionFrames6037884006)
		} else if message == "" {
			message = tr(i18n.KeyUiMotionFrames602f65f48d)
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
	target := ui.ButtonBase().Key("stage-shape").Label(tr(i18n.KeyUiMotionFrames608cc21f3b)).Style(s.Position(s.Absolute), s.Left(cx), s.Top(cy), s.Width(width*scale), s.Height(height*scale), s.Radius(radius), s.Cursor(s.CursorPointer), s.Background(s.Transparent), s.Shadow(s.BoxShadow{Y: 8, Blur: 22, Spread: -4, Color: AlphaCol(0, .36)}))
	target.OnClick(func() { a.musicStage.expandedDemo = !a.musicStage.expandedDemo; a.requestRebuild() })
	material := st.material
	target.Draw(func(p *ui.Painter, r ui.Rect) {
		if material == "LiquidGlass" || material == "MonetFrost" {
			blur := backdrop.blur
			if material == "LiquidGlass" {
				blur = backdrop.smoke
			}
			p.Clip(r, radius, func() { p.Image(blur, ui.Rect{X: r.X - cx, Y: r.Y - cy, W: w, H: h}, ui.Cover) })
		}
	})
	pad *= scale
	ui.Image(frame.Bitmap).Fit(ui.Contain).Style(s.Position(s.Absolute), s.Left(cx-pad), s.Top(cy-pad), s.Width(width*scale+2*pad), s.Height(height*scale+2*pad)).IgnoreInput(true)
}
