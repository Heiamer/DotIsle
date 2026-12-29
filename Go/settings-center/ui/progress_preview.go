package ui

import (
	"bytes"
	"dotisle/settings/i18n"
	"encoding/base64"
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

func fetchProgressPreviewBitmap(key progressPreviewKey) *ui.Bitmap {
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
	return ui.NewBitmap(img)
}

func (a *App) triggerProgressPreviewLoad(state *progressPreviewState, key progressPreviewKey, now time.Time, fetch func(progressPreviewKey) *ui.Bitmap) (string, bool) {
	if state.key == key && now.Before(state.retry) {
		return tr(i18n.KeyUiProgressPreview2f07db0d), false
	}
	if state.loading {
		return tr(i18n.KeyUiIsland60D280bad1), false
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
			if a.Page != PageSettings || a.SettingsTab != 133 || !a.Connected {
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
	return tr(i18n.KeyUiIsland60D280bad1), true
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
		Label(tr(i18n.KeyUiProgressPreview4f7539cd), x+8, y+4, 12, p.Scheme.OnSurfaceVariant, false, w-16)
		return
	}
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if state.key == key && state.bitmap != nil {
		ui.Image(state.bitmap).Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(28)).Label(tr(i18n.KeyUiProgressPreviewBae071c9)).IgnoreInput(true)
		return
	}
	label := tr(i18n.KeyUiIsland60D280bad1)
	now := time.Now()
	if state.key == key && now.Before(state.retry) {
		label = tr(i18n.KeyUiProgressPreview2f07db0d)
	} else if a.Win != nil && a.centerVisible && !state.loading {
		label, _ = a.triggerProgressPreviewLoad(state, key, now, fetchProgressPreviewBitmap)
	}
	Label(label, x+8, y+4, 12, p.Scheme.OnSurfaceVariant, false, w-16)
}
