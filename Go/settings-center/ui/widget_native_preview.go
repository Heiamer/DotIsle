package ui

import (
	"encoding/json"
	"time"

	"dotisle/settings/desktop"
	"github.com/egoist/mygo/ui"
)

type widgetPreviewKey struct {
	kind, size, material, source string
	opacity                      float64
	revision                     float64
}

type widgetPreviewResult struct {
	bitmap *ui.Bitmap
	at     time.Time
}

func previewSource(snapshot map[string]any, kind string) map[string]any {
	items, _ := snapshot["desktopWidgets"].([]any)
	for _, item := range items {
		widget, _ := item.(map[string]any)
		if widget["kind"] == kind && stateString(widget, "", "id") != "" {
			return widget
		}
	}
	return nil
}

func (a *App) previewContent(kind string) (map[string]any, map[string]any, bool) {
	if source := previewSource(a.State, kind); source != nil {
		return a.State, source, false
	}
	switch kind {
	case "note", "anniversary", "schedule", "weather", "storage", "worldClock":
		examples := a.widgetGalleryExamples(time.Now()).State
		return examples, previewSource(examples, kind), true
	}
	return a.State, nil, false
}

func (a *App) nativeWidgetPreview(c *ui.Context, kind, size string, x, y, w, h float32) bool {
	return a.widgetPreviewWithMaterial(c, kind, size, a.widgetLibraryMaterial(), x, y, w, h)
}

func (a *App) widgetPreviewWithMaterial(c *ui.Context, kind, size, material string, x, y, w, h float32) bool {
	state := a.widgetLibraryState()
	snapshot, source, example := a.previewContent(kind)
	id := stateString(source, "library-"+kind, "id")
	revision, _ := source["revision"].(float64)
	key := widgetPreviewKey{kind, size, material, id, a.widgetLibraryOpacity(), revision}
	result, cached := state.previews[key]
	spec := widgetThemePreviewForMaterial(material)
	if spec.isCoui {
		dims := widgetDims(size)
		scale := float32(1)
		if dims[0] > 0 {
			scale = w / float32(dims[0])
		}
		radius := min(spec.scaledRadius(scale), min(w, h)/2)
		if result.bitmap != nil {
			ui.Image(c, result.bitmap).Absolute().Left(x).Top(y).Width(w).Height(h).Fit(ui.Contain).Radius(radius).IgnoreInput(true)
		} else {
			opacity := a.widgetLibraryOpacity()
			if spec.hasBackdrop {
				ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(radius).
					Background(AlphaCol(spec.cardBackdropRGB, opacity)).IgnoreInput(true)
			}
			card := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(radius).
				Background(AlphaCol(spec.cardSurfaceRGB, spec.cardSurfaceA*opacity)).
				Border(1, AlphaCol(spec.borderRGB, spec.borderA)).Clip().IgnoreInput(true)
			label := "正在加载预览…"
			if cached {
				label = "预览不可用"
			}
			card.Children(func() {
				accentW := min(float32(24), max(float32(12), w*0.18))
				ui.Box(c).Absolute().Left(12).Top(12).Width(accentW).Height(4).Radius(2).
					Background(Col(spec.accentRGB)).IgnoreInput(true)
				CenteredText(c, label, 0, 0, w, h, 12, spec.textRGB, false).IgnoreInput(true)
			})
		}
	} else if result.bitmap != nil {
		ui.Image(c, result.bitmap).Absolute().Left(x).Top(y).Width(w).Height(h).Fit(ui.Contain).IgnoreInput(true)
	} else {
		label := "正在加载预览…"
		if cached {
			label = "预览不可用"
		}
		CenteredText(c, label, x, y, w, h, 12, 0xFFFFFF, false).IgnoreInput(true)
	}
	refresh := time.Minute
	if source != nil && !example {
		refresh = 2 * time.Second
	}
	if a.Win == nil || state.pending || cached && time.Since(result.at) < refresh {
		return example
	}
	state.pending = true
	placement := map[string]any{"id": id, "kind": kind, "size": size, "x": 0, "y": 0, "material": key.material, "opacity": key.opacity}
	if config, ok := source["config"].(map[string]any); ok {
		placement["config"] = config
	}
	payload, err := json.Marshal(map[string]any{"placement": placement, "snapshot": snapshot})
	if err != nil {
		state.pending = false
		return example
	}
	a.startAsync(func() {
		img, err := desktop.Preview(json.RawMessage(payload))
		a.applyAsync(func() {
			state.pending = false
			if state.previews == nil {
				state.previews = make(map[widgetPreviewKey]widgetPreviewResult)
			}
			// Keep a single revision per placement and a bounded set of offscreen cards.
			for old := range state.previews {
				if old.source == key.source && old.size == key.size && old.material == key.material && old != key {
					delete(state.previews, old)
				}
			}
			if len(state.previews) >= 20 {
				var oldest widgetPreviewKey
				var at time.Time
				for old, entry := range state.previews {
					if at.IsZero() || entry.at.Before(at) {
						oldest, at = old, entry.at
					}
				}
				delete(state.previews, oldest)
			}
			result := widgetPreviewResult{at: time.Now()}
			if err == nil {
				result.bitmap = ui.NewBitmap(img)
			}
			state.previews[key] = result
		})
	})
	return example
}
