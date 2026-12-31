package ui

import (
	"bytes"
	"encoding/base64"
	"image"
	"image/png"
	"time"

	"dotisle/settings/island"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type progressPreviewKey struct {
	Width   int    `json:"width"`
	Bar     string `json:"bar"`
	Thumb   string `json:"thumb"`
	ThumbOn bool   `json:"thumbOn"`
	Glow    bool   `json:"glow"`
	Spin    bool   `json:"spin"`
	Animate bool   `json:"animate"`
	Ink     uint32 `json:"ink"`
	Rail    uint32 `json:"rail"`
}

type progressPreviewState struct {
	key     progressPreviewKey
	bitmap  *ui.Bitmap
	loading bool
	retry   time.Time
	gen     uint64
}

func (a *App) clearProgressPreviewCache() {
	a.progressPreview.gen++
	a.progressPreview.bitmap = nil
	a.progressPreview.key = progressPreviewKey{}
	a.progressPreview.loading = false
	a.progressPreview.retry = time.Time{}
}

const progressPreviewPanicBackoff = 10 * time.Second

// fetchProgressPreviewImage 仅在后台协程执行 IPC 拉取与 PNG 解码，严禁在后台创建 GPU 位图。
func fetchProgressPreviewImage(key progressPreviewKey) image.Image {
	reply, err := island.Request("playbackProgressPreview", key)
	if err != nil || reply["success"] != true {
		return nil
	}
	encoded, _ := reply["png"].(string)
	data, err := base64.StdEncoding.DecodeString(encoded)
	if err != nil {
		return nil
	}
	img, err := png.Decode(bytes.NewReader(data))
	if err != nil {
		return nil
	}
	return img
}

func fetchProgressPreviewBitmap(key progressPreviewKey) *ui.Bitmap {
	img := fetchProgressPreviewImage(key)
	if img == nil {
		return nil
	}
	return ui.NewBitmap(img)
}

func (a *App) triggerProgressPreviewImageLoad(state *progressPreviewState, key progressPreviewKey, now time.Time, fetch func(progressPreviewKey) image.Image) (string, bool) {
	if state.key == key && now.Before(state.retry) {
		return "原生预览暂不可用", false
	}
	if state.loading {
		return "正在读取原生预览…", false
	}
	state.loading = true
	gen := state.gen
	a.startAsync(func() {
		img := fetch(key)
		a.applyAsync(func() {
			if state.gen != gen {
				return
			}
			state.loading = false
			if a.isCenterHidden() {
				return
			}
			stage := a.Page == PageIsland60 && a.islandBaseTab == islandMotionStage60
			if !a.Connected || (!stage && (a.Page != PageSettings || a.SettingsTab != 133)) {
				return
			}
			var bitmap *ui.Bitmap
			if img != nil {
				bitmap = ui.NewBitmap(img)
			}
			state.key, state.bitmap = key, bitmap
			state.retry = time.Now().Add(3 * time.Second)
		})
	}, func(any) {
		if state.gen != gen {
			return
		}
		state.loading = false
		state.key, state.bitmap = key, nil
		state.retry = time.Now().Add(progressPreviewPanicBackoff)
	})
	return "正在读取原生预览…", true
}

func (a *App) triggerProgressPreviewLoad(state *progressPreviewState, key progressPreviewKey, now time.Time, fetch func(progressPreviewKey) *ui.Bitmap) (string, bool) {
	if state.key == key && now.Before(state.retry) {
		return "原生预览暂不可用", false
	}
	if state.loading {
		return "正在读取原生预览…", false
	}
	state.loading = true
	gen := state.gen
	a.startAsync(func() {
		bitmap := fetch(key)
		a.applyAsync(func() {
			if state.gen != gen {
				return
			}
			state.loading = false
			if a.isCenterHidden() {
				return
			}
			stage := a.Page == PageIsland60 && a.islandBaseTab == islandMotionStage60
			if !a.Connected || (!stage && (a.Page != PageSettings || a.SettingsTab != 133)) {
				return
			}
			state.key, state.bitmap = key, bitmap
			state.retry = time.Now().Add(3 * time.Second)
		})
	}, func(any) {
		if state.gen != gen {
			return
		}
		state.loading = false
		state.key, state.bitmap = key, nil
		state.retry = time.Now().Add(progressPreviewPanicBackoff)
	})
	return "正在读取原生预览…", true
}

func (a *App) drawProgressPreview(p *Palette, x, y, w float32, thumbOn bool) {
	key := progressPreviewKey{
		Width: min(1200, max(80, int(w+.5))), Bar: a.islandString("ProgressBarStyle", "Normal"),
		Thumb: a.islandString("ProgressBarThumb", "Pill"), ThumbOn: thumbOn,
		Glow: a.islandBool("ProgressBarGlow", true), Spin: thumbOn && a.islandBool("ProgressBarThumbSpin", false),
		Animate: !a.reducedMotion(), Ink: p.Scheme.Primary, Rail: p.Scheme.OutlineVariant,
	}
	state := &a.progressPreview
	if !a.Connected {
		state.bitmap = nil
		Label("连接灵动岛后显示预览", x+8, y+4, 12, p.Scheme.OnSurfaceVariant, false, w-16)
		return
	}
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if state.key == key && state.bitmap != nil {
		ui.Image(state.bitmap).Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(28)).Label("播放进度条预览").IgnoreInput(true)
		return
	}
	label := "正在读取原生预览…"
	now := time.Now()
	if state.key == key && now.Before(state.retry) {
		label = "原生预览暂不可用"
	} else if a.Win != nil && a.centerVisible && !state.loading {
		label, _ = a.triggerProgressPreviewImageLoad(state, key, now, fetchProgressPreviewImage)
	}
	Label(label, x+8, y+4, 12, p.Scheme.OnSurfaceVariant, false, w-16)
}
