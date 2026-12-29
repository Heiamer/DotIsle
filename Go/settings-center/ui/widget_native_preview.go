package ui

import (
	"dotisle/settings/i18n"
	"encoding/json"
	"time"

	"dotisle/settings/desktop"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type widgetPreviewKey struct {
	kind, size, material, source, glassSig string
	opacity                                float64
	revision                               float64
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
	// 纯时间/静态日历类直接展示真实系统时间；其余组件在未摆放或暂无实时数据时自动使用隔离的精装样板数据（带「示例」标记），
	// 让组件库中所有 50 款卡片呈现苹果级完整观感而非空态毛坯。
	switch kind {
	case "clock", "analogClock", "glassClock", "squareClock", "moonPhase",
		"lunarCalendar", "yearProgress", "uptime", "quickToggle", "shortcuts", "quickDock":
		return a.State, nil, false
	default:
		examples := a.widgetGalleryExamples(time.Now()).State
		return examples, previewSource(examples, kind), true
	}
}

func (a *App) clearWidgetPreviewCache() {
	if a.widgetLibrary == nil {
		return
	}
	a.widgetLibrary.previewGen++
	a.widgetLibrary.previews = nil
	a.widgetLibrary.pending = false
}

func (a *App) nativeWidgetPreview(kind, size string, x, y, w, h float32) bool {
	return a.widgetPreviewWithMaterial(kind, size, a.widgetLibraryMaterial(), x, y, w, h)
}

func (a *App) widgetPreviewWithMaterial(kind, size, material string, x, y, w, h float32) bool {
	state := a.widgetLibraryState()
	snapshot, source, example := a.previewContent(kind)
	id := stateString(source, "library-"+kind, "id")
	revision, _ := source["revision"].(float64)
	glassSig := ""
	if material == "liquidGlass" || material == "monetFrost" {
		if rawGlass, err := json.Marshal(a.widgetGlassSettings()); err == nil {
			glassSig = string(rawGlass)
		}
	}
	key := widgetPreviewKey{kind, size, material, id, glassSig, a.widgetLibraryOpacity(), revision}
	result, cached := state.previews[key]
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if result.bitmap != nil {
		ui.Image(result.bitmap).Fit(ui.Contain).Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h)).IgnoreInput(true)
	} else {
		label := tr(i18n.KeyUiWidgetNativePreview3117effd)
		if cached {
			label = tr(i18n.KeyUiWidgetNativePreview5ab95f41)
		}
		CenteredText(label, x, y, w, h, 12, theme60(&a.Palette).secondary, false).IgnoreInput(true)
	}
	refresh := time.Minute
	if source != nil && !example {
		refresh = 2 * time.Second
	}
	if a.Win == nil || state.pending || cached && time.Since(result.at) < refresh {
		return example
	}
	state.pending = true
	gen := state.previewGen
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
			if state.previewGen != gen {
				return
			}
			state.pending = false
			if a.Win == nil || !a.centerVisible {
				return
			}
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
			// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			if err == nil {
				result.bitmap = ui.NewBitmap(img)
			}
			state.previews[key] = result
		})
	}, func(any) {
		if state.previewGen != gen {
			return
		}
		state.pending = false
		if a.Win == nil || !a.centerVisible {
			return
		}
		if state.previews == nil {
			state.previews = make(map[widgetPreviewKey]widgetPreviewResult)
		}
		state.previews[key] = widgetPreviewResult{at: time.Now()}
	})
	return example
}
