package ui

import (
	"bytes"
	"dotisle/settings/island"
	"encoding/base64"
	"encoding/json"
	"fmt"
	"image"
	"image/png"
	"time"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type layoutPreviewFrame struct {
	Width, Height, Padding float64
	Elements               []musicElement
	HasTrack               bool
	Bitmap                 *ui.Bitmap
}

type layoutPreviewKey struct {
	Draft, Appearance, Track, Lyrics string
	Second                           int
}

func (a *App) onLayoutEditor() bool {
	if a.Page == PageSettings && a.SettingsTab == TabLayoutEditor {
		return true
	}
	return a.Shell60 && a.Page == PageIsland60 && a.islandBaseTab == 4
}

func (a *App) clearLayoutPreviewBitmap() {
	editor := a.musicEditor
	if editor == nil {
		return
	}
	editor.Preview = nil
	editor.PreviewKey = layoutPreviewKey{}
	editor.PreviewLoad = false
}

func (a *App) releaseLayoutPreview() {
	editor := a.musicEditor
	if editor == nil || (a.onLayoutEditor() && a.Connected) {
		return
	}
	editor.Preview = nil
	editor.PreviewKey = layoutPreviewKey{}
	if !a.onLayoutEditor() && !editor.Pending && layoutJSON(editor.Draft) == editor.Baseline {
		a.musicEditor = nil
	}
}

func (a *App) musicPreviewAppearance() []any {
	preview, _ := a.State["musicPreview"].(map[string]any)
	appearance := []any{preview["width"], a.State["settingsDark"]}
	for _, key := range []string{
		"FontSize", "IslandFontFamilyRender", "ClassicCapsuleMaterial", "IslandMaterial", "IslandSizeMode", "MiniMaterial", "MiniExpandedMaterial", "PopupMaterial",
		"IslandColorSource", "IslandDynamicSeedColor", "DynamicColorHighContrast", "ExpandedMonetEnabled",
		"ExpandedCoverOverlay", "ExpandedTextColor", "ExpandedComponentColor", "LyricProgressColor", "LyricColorFromCover", "TransportTheme",
		"AcrylicCardFrost", "AcrylicCardOpacity", "IslandOpacity", "Translation", "TranslationButton", "Motion",
		"MusicExpandedLayout", "ProgressBarGlow", "MusicLyricGlow", "ProgressBarStyle", "ProgressBarThumb", "ProgressBarThumbEnabled", "ProgressBarThumbSpin",
	} {
		appearance = append(appearance, a.pref(key))
	}
	return appearance
}

func (a *App) requestLayoutPreview(e *musicEditor) {
	if a.Win == nil || !a.centerVisible || !a.Connected || e.PreviewLoad || e.Pending {
		return
	}
	preview, _ := a.State["musicPreview"].(map[string]any)
	frame := a.lyricFrame()
	elapsed, _ := preview["elapsed"].(float64)
	key := layoutPreviewKey{
		Draft: layoutJSON(e.Draft), Appearance: layoutJSON(a.musicPreviewAppearance()),
		Track:  layoutJSON([]any{a.State["title"], a.State["artist"], a.State["isPlaying"], preview["duration"], preview["coverPath"]}),
		Lyrics: layoutJSON([]any{frame["currentLine"], frame["currentTranslation"], frame["nextLine"]}),
		Second: int(elapsed),
	}
	if e.Preview != nil && e.PreviewKey == key {
		return
	}
	interval := time.Second
	if key.Draft != e.PreviewKey.Draft || key.Appearance != e.PreviewKey.Appearance || key.Track != e.PreviewKey.Track || key.Lyrics != e.PreviewKey.Lyrics {
		interval = 220 * time.Millisecond
	}
	if e.PreviewError != "" {
		interval = 3 * time.Second
	}
	if time.Since(e.PreviewAt) < interval {
		return
	}
	e.PreviewLoad, e.PreviewAt = true, time.Now()
	a.startAsync(func() {
		reply, err := island.Request("musicLayoutPreview", json.RawMessage(key.Draft))
		var next *layoutPreviewFrame
		var img image.Image
		if err == nil {
			next, img, err = decodeLayoutPreview(reply)
		}
		a.applyAsync(func() {
			e.PreviewLoad = false
			if !a.onLayoutEditor() || !a.centerVisible || !a.Connected || a.musicEditor != e {
				return
			}
			if err != nil {
				e.Preview, e.PreviewError = nil, err.Error()
				return
			}
			if e.Preview != nil {
				next.Bitmap = e.Preview.Bitmap
				next.Bitmap.Update(img)
			} else {
				next.Bitmap = ui.NewBitmap(img)
			}
			e.Preview, e.PreviewKey, e.PreviewError = next, key, ""
		})
	}, func(any) {
		e.PreviewLoad = false
		e.PreviewAt = time.Now()
		e.PreviewError = "生成预览时发生内部异常"
	})
}

func decodeLayoutPreview(reply map[string]any) (*layoutPreviewFrame, image.Image, error) {
	if reply["success"] != true {
		return nil, nil, fmt.Errorf("%s", stateString(reply, "原生预览不可用", "message"))
	}
	encoded, _ := reply["png"].(string)
	data, err := base64.StdEncoding.DecodeString(encoded)
	if err != nil {
		return nil, nil, err
	}
	img, err := png.Decode(bytes.NewReader(data))
	if err != nil {
		return nil, nil, err
	}
	next := new(layoutPreviewFrame)
	for k, dst := range map[string]*float64{"width": &next.Width, "height": &next.Height, "padding": &next.Padding} {
		*dst, _ = reply[k].(float64)
	}
	if next.Width <= 0 || next.Height <= 0 || next.Padding < 0 {
		return nil, nil, fmt.Errorf("原生预览尺寸无效")
	}

	next.HasTrack, _ = reply["hasTrack"].(bool)
	if err := json.Unmarshal([]byte(layoutJSON(reply["elements"])), &next.Elements); err != nil {
		return nil, nil, err
	}
	return next, img, nil
}

func (e *musicEditor) editorElements() []musicElement {
	if e.Preview == nil {
		return e.Geometry
	}
	// Persist X/width in the existing 400 DIP design coordinates, not the island's width.
	out := make([]musicElement, len(e.Preview.Elements))
	for i, element := range e.Preview.Elements {
		element.X *= 400 / e.Preview.Width
		element.W *= 400 / e.Preview.Width
		out[i] = element
	}
	return out
}

func (a *App) drawLayoutPreview(p *Palette, e *musicEditor, x, y, w, h float32) {
	frame := e.Preview
	if frame == nil {
		if a.Win == nil {
			// The headless tester can exercise the layout handles without a live pipe.
			frame = &layoutPreviewFrame{Width: 400, Height: e.Height, Elements: e.Geometry}
		} else {
			label := "正在读取原生预览…"
			if !a.Connected {
				label = "灵动岛未连接"
			} else if e.PreviewError != "" {
				label = e.PreviewError
			}
			Label(label, x+32, y+h/2-10, 13, p.Scheme.OnSurfaceVariant, false, w-64)
			return
		}
	}
	width, height, pad := float32(frame.Width), float32(frame.Height), float32(frame.Padding)
	cw, ch := width+2*pad, height+2*pad
	scale := min((w-52)/cw, (h-16)/max(ch, 1))
	ui.Box().Key("music-layout-canvas").Style(s.Position(s.Absolute), s.Left(x+(w-scale*cw)/2), s.Top(y+(h-scale*ch)/2), s.Width(cw), s.Height(ch), s.Origin(0, 0), s.Scale(scale)).Label("灵动岛布局实时预览").Children(func() {
		if frame.Bitmap != nil {
			ui.Image(frame.Bitmap).Label("灵动岛音乐布局实时预览图").Style(s.Position(s.Absolute), s.Width(s.Fill), s.Height(s.Fill)).IgnoreInput(true)
		}
		for _, element := range frame.Elements {
			node := ui.ButtonBase().Key(fmt.Sprintf("music-layout-%d", element.ID)).Style(s.Position(s.Absolute), s.Left(pad+float32(element.X)), s.Top(pad+float32(element.Y)), s.Width(float32(element.W)), s.Height(float32(element.H)), s.Radius(5)).Label("布局元素" + element.Label).FocusRing(false)
			if e.Selected == element.ID {
				node.Style(s.BorderWidth(1.5), s.BorderColor(Col(p.Scheme.Primary)))
			}
			if !e.Pending {
				elem := element
				designScale := 400 / width
				elem.X *= float64(designScale)
				node.OnKey(func(ev ui.KeyEvent) bool {
					if e.Pending {
						return false
					}
					step := float32(4)
					if ev.Mods&ui.Shift != 0 {
						step = 1
					}
					switch ev.Key {
					case ui.KeyEnter, ui.KeySpace:
						e.Selected, e.Tab, e.Scroll = elem.ID, 0, *ui.NewScrollState()
						a.requestRebuild()
						return true
					case ui.KeyLeft:
						e.Selected = elem.ID
						e.drag(elem, -step*designScale, 0, true)
						e.drag(elem, 0, 0, false)
						a.requestRebuild()
						return true
					case ui.KeyRight:
						e.Selected = elem.ID
						e.drag(elem, step*designScale, 0, true)
						e.drag(elem, 0, 0, false)
						a.requestRebuild()
						return true
					case ui.KeyUp:
						e.Selected = elem.ID
						e.drag(elem, 0, -step, true)
						e.drag(elem, 0, 0, false)
						a.requestRebuild()
						return true
					case ui.KeyDown:
						e.Selected = elem.ID
						e.drag(elem, 0, step, true)
						e.drag(elem, 0, 0, false)
						a.requestRebuild()
						return true
					}
					return false
				})
				node.OnPointer(func(ev ui.PointerEvent) {
					if e.Pending {
						return
					}
					switch ev.Kind {
					case ui.PointerPress:
						if ev.Button != 0 {
							return
						}
						e.Selected, e.Tab, e.Scroll = elem.ID, 0, *ui.NewScrollState()
						e.DragActive = true
						e.DragLastX, e.DragLastY = ev.Window.X, ev.Window.Y
					case ui.PointerMove:
						if !e.DragActive {
							return
						}
						dx := (ev.Window.X - e.DragLastX) / max(scale, 0.01)
						dy := (ev.Window.Y - e.DragLastY) / max(scale, 0.01)
						if dx == 0 && dy == 0 {
							return
						}
						e.DragLastX, e.DragLastY = ev.Window.X, ev.Window.Y
						e.drag(elem, dx*designScale, dy, true)
					case ui.PointerRelease, ui.PointerCancel:
						if e.DragActive {
							e.DragActive = false
							e.drag(elem, 0, 0, false)
							a.requestRebuild()
						}
					}
				})
			}
		}
	})
}
