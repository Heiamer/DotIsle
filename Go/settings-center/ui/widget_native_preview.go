package ui

import (
	"encoding/json"
	"time"

	"dotisle/settings/desktop"
	"github.com/egoist/mygo/ui"
)

type widgetPreviewKey struct {
	kind, size, material string
	opacity              float64
}

type widgetPreviewResult struct {
	bitmap *ui.Bitmap
	at     time.Time
}

func (a *App) nativeWidgetPreview(c *ui.Context, kind, size string, x, y, w, h float32) {
	state := a.widgetLibraryState()
	key := widgetPreviewKey{kind, size, a.widgetLibraryMaterial(), a.widgetLibraryOpacity()}
	result, cached := state.previews[key]
	if result.bitmap != nil {
		ui.Image(c, result.bitmap).Absolute().Left(x).Top(y).Width(w).Height(h).Fit(ui.Contain).IgnoreInput(true)
	} else {
		label := "正在加载预览…"
		if cached {
			label = "预览不可用"
		}
		CenteredText(c, label, x, y, w, h, 12, 0xFFFFFF, false).IgnoreInput(true)
	}
	if a.Win == nil || state.pending || cached && time.Since(result.at) < time.Minute {
		return
	}
	state.pending = true
	placement := map[string]any{"id": "library-" + kind, "kind": kind, "size": size, "x": 0, "y": 0, "material": key.material, "opacity": key.opacity}
	payload, err := json.Marshal(map[string]any{"placement": placement, "snapshot": a.State})
	if err != nil {
		state.pending = false
		return
	}
	a.startAsync(func() {
		img, err := desktop.Preview(json.RawMessage(payload))
		a.applyAsync(func() {
			state.pending = false
			if state.previews == nil || len(state.previews) >= 120 {
				state.previews = make(map[widgetPreviewKey]widgetPreviewResult)
			}
			result := widgetPreviewResult{at: time.Now()}
			if err == nil {
				result.bitmap = ui.NewBitmap(img)
			}
			state.previews[key] = result
		})
	})
}
