package ui

import (
	"dotisle/settings/desktop"
	"dotisle/settings/i18n"
	"dotisle/settings/island"
	"dotisle/settings/ui/core"
	"encoding/json"
	"fmt"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"math"
	"time"
)

type musicSlot struct {
	Kind    string `json:"kind"`
	Visible bool   `json:"visible"`
}
type musicPlacement struct {
	Element int      `json:"element"`
	X       float64  `json:"x"`
	Y       float64  `json:"y"`
	Width   *float64 `json:"width,omitempty"`
}
type musicLayout struct {
	Version        int              `json:"version"`
	Enabled        bool             `json:"enabled"`
	Modules        []musicSlot      `json:"modules"`
	Alignment      int              `json:"alignment"`
	Gap            float64          `json:"gap"`
	CoverSize      float64          `json:"coverSize"`
	ShowCover      bool             `json:"showCover"`
	Controls       []int            `json:"controls"`
	TransportTheme string           `json:"transportTheme"`
	BarStyle       string           `json:"barStyle"`
	ThumbStyle     string           `json:"thumbStyle"`
	ThumbEnabled   bool             `json:"thumbEnabled"`
	ThumbSpin      bool             `json:"thumbSpin"`
	Elements       []musicPlacement `json:"elements,omitempty"`
}
type musicElement struct {
	ID         int    `json:"id"`
	Label      string `json:"label"`
	Resizable  bool   `json:"resizable"`
	X, Y, W, H float64
}

// TODO(mygo 1.0): a ui.ScrollState is made with ui.NewScrollState() and bound with .TrackScroll(state); read its X(), Y(), MaxX() and MaxY(), and scroll with state.ScrollTo(x, y) (math.MaxFloat32 is the end)
type musicEditor struct {
	BaseLayout      string
	FontSize        float64
	Draft           musicLayout
	Baseline        string
	Undo, Redo      []string
	Selected        int
	Geometry        []musicElement
	Height          float64
	Cache           string
	Error           string
	Pending         bool
	DragID          int
	DragActive      bool
	DragLastX       float32
	DragLastY       float32
	DragBefore      string
	DragX, DragY    float64
	Tab             int
	Scroll          ui.ScrollState
	InspectorHeight float32
	Sliders         map[string]*editorSliderState
	Preview         *layoutPreviewFrame
	PreviewLoad     bool
	PreviewKey      layoutPreviewKey
	PreviewAt       time.Time
	PreviewError    string
	Applied         bool
}

var nativeMusicLayout = desktop.Layout

var layoutThumbs = append(append([][2]string{{tr(i18n.KeyUiLayoutEditor9148b805), "None"}}, leafProgressThumbs...),
	[2]string{tr(i18n.KeyUiLayoutEditor8fba6cd6), "Default"}, [2]string{tr(i18n.KeyUiLayoutEditorBd3f702e), "Cookie"}, [2]string{tr(i18n.KeyUiLayoutEditor22b4c437), "Clover"}, [2]string{tr(i18n.KeyUiLayoutEditor1a3e5d37), "Clover8"},
	[2]string{tr(i18n.KeyUiLayoutEditor92e5dcd9), "Gem"}, [2]string{tr(i18n.KeyUiLayoutEditorB721d167), "Triangle"}, [2]string{tr(i18n.KeyUiLayoutEditorFe8391d0), "Pentagon"}, [2]string{tr(i18n.KeyUiLayoutEditor0a79a03b), "Cookie12"})

func (layout *musicLayout) selectThumb(value string) {
	layout.ThumbEnabled = value != "None"
	if layout.ThumbEnabled {
		layout.ThumbStyle = value
	}
}

func layoutJSON(value any) string { raw, _ := json.Marshal(value); return string(raw) }
func decodeLayout(value any, base string, font float64) (musicLayout, []musicElement, float64, error) {
	result, err := nativeMusicLayout(map[string]any{"draft": value, "baseLayout": base, "fontSize": font})
	if err != nil {
		return musicLayout{}, nil, 0, err
	}
	var layout musicLayout
	var elements []musicElement
	if err = json.Unmarshal([]byte(layoutJSON(result["layout"])), &layout); err != nil {
		return layout, nil, 0, err
	}
	if err = json.Unmarshal([]byte(layoutJSON(result["elements"])), &elements); err != nil {
		return layout, nil, 0, err
	}
	height, _ := result["height"].(float64)
	return layout, elements, height, nil
}
func (e *musicEditor) refresh() {
	key := layoutJSON([]any{e.Draft, e.BaseLayout, e.FontSize})
	if key == e.Cache {
		return
	}
	_, elements, height, err := decodeLayout(e.Draft, e.BaseLayout, e.FontSize)
	if err != nil {
		e.Error = err.Error()
		return
	}
	e.Geometry, e.Height, e.Cache = elements, height, key
	e.Error = ""
}
func (e *musicEditor) change(change func(*musicLayout)) {
	e.edit(change, true)
}
func (e *musicEditor) edit(change func(*musicLayout), enable bool) {
	if e.Pending {
		return
	}
	before := layoutJSON(e.Draft)
	change(&e.Draft)
	if layoutJSON(e.Draft) != before {
		if enable {
			e.Draft.Enabled = true
		}
		e.Applied = false
		e.record(before)
		e.refresh()
	}
}
func (e *musicEditor) record(before string) {
	e.Undo = append(e.Undo, before)
	if len(e.Undo) > 80 {
		e.Undo = e.Undo[len(e.Undo)-80:]
	}
	e.Redo = nil
}
func (e *musicEditor) restore(raw string) {
	var restored musicLayout
	if err := json.Unmarshal([]byte(raw), &restored); err != nil {
		e.Error = err.Error()
		return
	}
	e.Draft = restored
	e.refresh()
}
func (e *musicEditor) restoreSaved() {
	var restored musicLayout
	if err := json.Unmarshal([]byte(e.Baseline), &restored); err != nil {
		e.Error = err.Error()
		return
	}
	e.edit(func(l *musicLayout) { *l = restored }, false)
}
func (e *musicEditor) drag(element musicElement, dx, dy float32, active bool) {
	if e.Pending {
		return
	}
	if active {
		// A press without movement only selects; it must not enable a custom layout.
		if dx == 0 && dy == 0 {
			return
		}
		if e.DragID != element.ID {
			e.DragID = element.ID
			e.DragBefore = layoutJSON(e.Draft)
			e.DragX, e.DragY = element.X, element.Y
		}
		e.DragX += float64(dx)
		e.DragY += float64(dy)
		e.place(element.ID, e.DragX, e.DragY, nil)
		e.Cache = ""
	} else if e.DragID == element.ID {
		if layoutJSON(e.Draft) != e.DragBefore {
			e.record(e.DragBefore)
		}
		e.DragID = -1
	}
}
func (e *musicEditor) history(redo bool) {
	if e.Pending {
		return
	}
	from, to := &e.Undo, &e.Redo
	if redo {
		from, to = &e.Redo, &e.Undo
	}
	if len(*from) == 0 {
		return
	}
	*to = append(*to, layoutJSON(e.Draft))
	raw := (*from)[len(*from)-1]
	*from = (*from)[:len(*from)-1]
	e.restore(raw)
}
func (e *musicEditor) maxElementY(id int) float64 {
	for _, element := range e.Geometry {
		if element.ID == id {
			h := element.H
			if id == 6 {
				h = h * 43 / 22
			} // Leave room for the native seek activation chip.
			return math.Max(12, e.Height-h-10)
		}
	}
	return math.Max(12, e.Height-34)
}

func (e *musicEditor) place(id int, x, y float64, width *float64) {
	e.Applied = false
	// 首次拖动/调整任意元素时，一次性将当前可见的所有元素坐标快照锁定到 Draft.Elements，
	// 彻底防止启用自定义布局瞬间其他未拖动元素回退到老垂直堆叠模板导致“一动就变布局”！
	if len(e.Draft.Elements) == 0 && len(e.Geometry) > 0 {
		for _, g := range e.Geometry {
			var wPtr *float64
			if g.Resizable && g.W >= 24 {
				v := math.Max(24, math.Min(376, math.Round(g.W)))
				wPtr = &v
			}
			e.Draft.Elements = append(e.Draft.Elements, musicPlacement{
				Element: g.ID,
				X:       math.Max(12, math.Min(388, math.Round(g.X))),
				Y:       math.Max(12, math.Min(e.maxElementY(g.ID), math.Round(g.Y))),
				Width:   wPtr,
			})
		}
	}
	x = math.Max(12, math.Min(388, math.Round(x/4)*4))
	y = math.Max(12, math.Min(e.maxElementY(id), math.Round(y/4)*4))
	if width != nil {
		v := math.Max(24, math.Min(376, math.Round(*width/4)*4))
		width = &v
	}
	for i := range e.Draft.Elements {
		if e.Draft.Elements[i].Element == id {
			p := &e.Draft.Elements[i]
			p.X, p.Y = x, y
			if width != nil {
				p.Width = width
			}
			e.Draft.Enabled = true
			return
		}
	}
	e.Draft.Elements = append(e.Draft.Elements, musicPlacement{id, x, y, width})
	e.Draft.Enabled = true
}
func (a *App) applyMusicLayout() {
	e := a.musicEditor
	if e == nil || e.Pending || !a.Connected || a.Win == nil {
		return
	}
	_, _, _, err := decodeLayout(e.Draft, e.BaseLayout, e.FontSize)
	if err != nil {
		e.Error = err.Error()
		return
	}
	raw := layoutJSON(e.Draft)
	var value any
	_ = json.Unmarshal([]byte(raw), &value)
	e.Pending = true
	a.startAsync(func() {
		reply, err := island.Request("update", map[string]any{"key": "MusicCustomLayout", "value": value})
		a.applyAsync(func() {
			e.Pending = false
			if err != nil {
				e.Error = err.Error()
				return
			}
			if reply["success"] != true {
				e.Error = stateString(reply, tr(i18n.KeyUiLayoutEditor19e616ca), "message")
				return
			}
			e.Baseline = raw
			e.Error = ""
			e.Applied = true
		})
	}, func(any) {
		e.Pending = false
		e.Error = tr(i18n.KeyUiLayoutEditorD57b1633)
	})
}

func (a *App) seedCustomLayoutStyles(l *musicLayout) {
	l.TransportTheme = a.leafString("TransportTheme", "Layered")
	l.BarStyle = a.leafString("ProgressBarStyle", "Normal")
	l.ThumbStyle = a.leafString("ProgressBarThumb", "Pill")
	l.ThumbEnabled = a.leafBool("ProgressBarThumbEnabled", false)
	l.ThumbSpin = a.leafBool("ProgressBarThumbSpin", false)
}

func (e *musicEditor) resetLayout(stylesOnly bool) {
	draft, _, _, err := decodeLayout(nil, e.BaseLayout, e.FontSize)
	if err != nil {
		e.Error = err.Error()
		return
	}
	e.edit(func(layout *musicLayout) {
		if !stylesOnly {
			*layout = draft
			return
		}
		layout.TransportTheme, layout.BarStyle = draft.TransportTheme, draft.BarStyle
		layout.ThumbStyle, layout.ThumbEnabled, layout.ThumbSpin = draft.ThumbStyle, draft.ThumbEnabled, draft.ThumbSpin
	}, stylesOnly)
}

// The editor is a bounded workbench: the preview stays on screen while only
// the inspector scrolls. No settings are appended below the preview.
func (a *App) musicLayoutEditor(p *Palette, x, y, w float32) float32 {
	if a.musicEditor == nil {
		draft, elements, height, err := decodeLayout(a.settings()["MusicCustomLayout"], a.leafString("MusicExpandedLayout", "Console"), a.leafFloat("FontSize", 14))
		if err != nil {
			Label(tr(i18n.KeyUiLayoutEditor943eea39)+err.Error(), x, y, 13, p.Scheme.Error, false, w)
			return y + 60
		}
		if !draft.Enabled {
			a.seedCustomLayoutStyles(&draft)
		}
		selected := -1
		if len(elements) > 0 {
			selected = elements[0].ID
			for _, element := range elements {
				if element.ID == 1 {
					selected = 1
					break
				}
			}
		}
		a.musicEditor = &musicEditor{Draft: draft, Baseline: layoutJSON(draft), Geometry: elements, Height: height, Selected: selected, DragID: -1}
	}
	e, s := a.musicEditor, &p.Scheme
	e.BaseLayout, e.FontSize = a.leafString("MusicExpandedLayout", "Console"), a.leafFloat("FontSize", 14)
	e.refresh()
	a.requestLayoutPreview(e)
	Label(tr(i18n.KeyUiLayoutEditorEcf83e08), x, y+9, 13, s.OnSurface, true, 90)
	Switch(p, tr(i18n.KeyUiLayoutEditor29bf0861), x+92, y+6, e.Draft.Enabled, func() {
		e.edit(func(l *musicLayout) {
			l.Enabled = !l.Enabled
		}, false)
	})
	Button(p, tr(i18n.KeyUiLayoutEditorA59d66b9), x+161, y, 62, 36, tr(i18n.KeyUiLayoutEditor9fcefd8d), "", true, len(e.Undo) > 0 && !e.Pending, func() { e.history(false) })
	Button(p, tr(i18n.KeyUiLayoutEditor2f15566e), x+231, y, 62, 36, tr(i18n.KeyUiLayoutEditor1238f0d3), "", true, len(e.Redo) > 0 && !e.Pending, func() { e.history(true) })
	applyLabel := tr(i18n.KeyUiLayoutEditor4d2bbabb)
	if e.Applied && layoutJSON(e.Draft) == e.Baseline {
		applyLabel = tr(i18n.KeyUiLayoutEditorC99c6952)
	}
	Button(p, tr(i18n.KeyUiLayoutEditorE259b36e), x+w-136, y, 136, 36, applyLabel, "check", false, a.Connected && !e.Pending && layoutJSON(e.Draft) != e.Baseline, a.applyMusicLayout)
	y += 52
	panelH := max(float32(400), float32(clipH)-y-24)
	previewW := min(float32(480), (w-16)*.46)
	rightX, rightW := x+previewW+16, w-previewW-16
	Panel(p, x, y, previewW, panelH, s.Container).Label(tr(i18n.KeyUiLayoutEditor2b59823e))
	Label(tr(i18n.KeyUiIsland60F95aacf3), x+20, y+18, 15, s.OnSurface, true, previewW-130)
	if e.Preview != nil {
		Label(fmt.Sprintf("%.0f × %.0f", e.Preview.Width, e.Preview.Height), x+previewW-108, y+20, 12, s.OnSurfaceVariant, false, 92)
	}
	stageY, stageH := y+56, panelH-140
	// TODO(mygo 1.0): .Width(previewW - 32) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Height(stageH) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+16), style.Top(stageY), style.Width(previewW-32), style.Height(stageH), style.Radius(16), style.Background(Col(s.High))).IgnoreInput(true).
		Draw(func(pc *ui.Painter, r ui.Rect) {
			var grid ui.Path
			for dx := float32(24); dx < r.W; dx += 24 {
				grid.MoveTo(r.X+dx, r.Y)
				grid.LineTo(r.X+dx, r.Y+r.H)
			}
			for dy := float32(24); dy < r.H; dy += 24 {
				grid.MoveTo(r.X, r.Y+dy)
				grid.LineTo(r.X+r.W, r.Y+dy)
			}
			pc.StrokePath(&grid, 1, AlphaCol(s.OnSurface, .035))
		})
	a.drawLayoutPreview(p, e, x, stageY, previewW, stageH)
	Button(p, tr(i18n.KeyUiLayoutEditor32275404), x+16, y+panelH-48, (previewW-40)/2, 32, tr(i18n.KeyUiLayoutEditor94042b5c), "", true, !e.Pending && layoutJSON(e.Draft) != e.Baseline, e.restoreSaved)
	Button(p, tr(i18n.KeyUiLayoutEditorD36d1be9), x+24+(previewW-40)/2, y+panelH-48, (previewW-40)/2, 32, tr(i18n.KeyUiLayoutEditorE003f209), "", true, !e.Pending, func() {
		e.resetLayout(false)
	})
	Panel(p, rightX, y, rightW, panelH, s.Container).Label(tr(i18n.KeyUiLayoutEditorD6c8f7a6))
	Segmented(p, rightX+16, y+14, rightW-32, []string{tr(i18n.KeyUiLayoutEditor74f529b6), tr(i18n.KeyUiLayoutEditorB0961e17), tr(i18n.KeyUiIslandGroups60C1bebd4a), tr(i18n.KeyUiLayoutEditorA6a6eaa2), tr(i18n.KeyUiLayoutEditor393a6c91)}, e.Tab, func(tab int) {
		e.Tab = tab
		// TODO(mygo 1.0): a ui.ScrollState is made with ui.NewScrollState() and bound with .TrackScroll(state); read its X(), Y(), MaxX() and MaxY(), and scroll with state.ScrollTo(x, y) (math.MaxFloat32 is the end)
		e.Scroll = ui.ScrollState{}
	})
	if e.Error != "" {
		Label(e.Error, rightX+20, y+58, 12, s.Error, false, rightW-40)
	}
	inset := float32(64)
	if e.Error != "" {
		inset = 88
	}
	// TODO(mygo 1.0): .Left(rightX + 16) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Width(rightW - 32) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Height(panelH - inset - 16) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.ScrollView().Key("layout-inspector-"+itoa(e.Tab)).Style(style.Position(style.Absolute), style.Left(rightX+16), style.Top(y+inset), style.Width(rightW-32), style.Height(panelH-inset-16)).
		Scrollbars(true).TrackScroll(ensureScroll(&e.Scroll)).Label(tr(i18n.KeyUiLayoutEditor13e781af)).Children(func() {
		// TODO(mygo 1.0): .Width(rightW - 32) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Height(max(e.InspectorHeight, panelH-inset-16)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Width(rightW-32), style.Height(max(e.InspectorHeight, panelH-inset-16))).Children(func() {
			nextH := a.layoutInspector(p, 0, 0, rightW-32) + 8
			if nextH != e.InspectorHeight {
				e.InspectorHeight = nextH
				// TODO(mygo 1.0): c.AnimationFrame is gone: an animated value (ui.NewAnimated, ui.Spring) or ui.OnFrame asks for frames while it moves; in a Draw, p.RepaintNext()
				a.requestAnimFrame()
			}
		})
	})
	return y + panelH
}

type editorSliderState struct {
	Value       float64
	Before      string
	Held        bool
	Last        float64
	Committed   float64
	Initialized bool
	sig         *ui.Signal[float64]
	fracSig     *ui.Signal[float64]
	pressedSig  *ui.Signal[bool]
}

func (a *App) hasEditorSliderDrag() bool {
	if a == nil || a.musicEditor == nil {
		return false
	}
	for _, st := range a.musicEditor.Sliders {
		if st != nil && st.Held {
			return true
		}
	}
	return false
}

// Stream the draft during the captured gesture but record one undo entry at
// release. The shared settings slider intentionally commits only on release.
func (e *musicEditor) slider(p *Palette, label string, x, y, w float32, value, lo, hi float64, set func(float64)) {
	if e.Sliders == nil {
		e.Sliders = map[string]*editorSliderState{}
	}
	st := e.Sliders[label]
	if st == nil {
		st = &editorSliderState{}
		e.Sliders[label] = st
	}
	if !st.Initialized || (!st.Held && value != st.Committed) {
		st.Value = value
	}
	st.Committed = value
	if st.sig == nil {
		st.sig = ui.NewSignal(st.Value)
	} else if st.sig.Peek() != st.Value {
		st.sig.Set(st.Value)
	}
	frac := core.LeafFraction(st.Value, lo, hi)
	if st.fracSig == nil {
		st.fracSig = ui.NewSignal(frac)
	} else if st.fracSig.Peek() != frac {
		st.fracSig.Set(frac)
	}
	if st.pressedSig == nil {
		st.pressedSig = ui.NewSignal(st.Held)
	}
	knob := ui.SliderBase(st.sig, lo, hi).Style(style.Position(style.Absolute), style.Left(x), style.Top(y+24), style.Width(w), style.Height(28)).Label(tr(i18n.KeyUiLayoutEditorB0961e17) + label).
		Disabled(e.Pending).DimDisabled(false).FocusRing(false)
	app := currentBuildApp
	knob.OnPointer(func(ev ui.PointerEvent) {
		if e.Pending || ev.Button != 0 {
			return
		}
		switch ev.Kind {
		case ui.PointerPress:
			if !st.Held {
				st.Before = layoutJSON(e.Draft)
				st.Held = true
				st.pressedSig.Set(true)
			}
		case ui.PointerRelease, ui.PointerCancel:
			if st.Held {
				st.Held = false
				st.pressedSig.Set(false)
				v := st.sig.Peek()
				st.Value = v
				st.fracSig.Set(core.LeafFraction(v, lo, hi))
				if v != value {
					set(v)
					e.Draft.Enabled = true
					e.Applied = false
				}
				e.refresh()
				if layoutJSON(e.Draft) != st.Before {
					e.record(st.Before)
				}
				if app != nil {
					app.Refresh()
				}
			}
		}
	})
	knob.OnChange(func() {
		if e.Pending {
			return
		}
		v := st.sig.Peek()
		st.Value = v
		st.fracSig.Set(core.LeafFraction(v, lo, hi))
		if st.Held {
			set(v)
			e.Draft.Enabled = true
			e.Applied = false
			e.refresh()
		} else {
			e.change(func(l *musicLayout) { set(v) })
		}
		if app != nil {
			app.requestRebuild()
		}
	})
	st.Last, st.Initialized = st.Value, true
	Label(label, x, y, 12, p.Scheme.OnSurface, true, w-90)
	valBox := ui.Box().Style(style.Position(style.Absolute), style.Left(x+w-78), style.Top(y), style.Width(78))
	valBox.Children(func() {
		ui.Text(func() string {
			return fmt.Sprintf("%.0f px", st.sig.Get())
		}).Style(style.Font(UIFont), style.FontSize(12), style.FixedLineHeight(LineHeight(12)), style.TextColor(Col(p.Scheme.OnSurfaceVariant)), style.SingleLine(true))
	})
	knob.Children(func() { sliderVisualReactive(p, w, 28, st.fracSig, st.pressedSig, !e.Pending) })
}

func (a *App) layoutInspector(p *Palette, x, y, w float32) float32 {
	e, s := a.musicEditor, &p.Scheme
	names := map[string]string{"header": tr(i18n.KeyUiLayoutEditorBa9994a4), "lyrics": tr(i18n.KeyUiLayoutEditor56157203), "translation": tr(i18n.KeyUiLayoutEditor8bd56fc9), "status": tr(i18n.KeyUiLayoutEditor96eeab52), "progress": tr(i18n.KeyUiDashboard7a5c0fd3), "controls": tr(i18n.KeyUiLayoutEditor314c9abd)}
	controlNames := map[int]string{9: tr(i18n.KeyUiLayoutEditor28aa475a), 16: tr(i18n.KeyWidgetAudioVolume), 3: tr(i18n.KeyWidgetMenuPrevTrack), 4: tr(i18n.KeyWidgetMenuPlayPause), 5: tr(i18n.KeyWidgetMenuNextTrack), 6: tr(i18n.KeyUiLayoutEditor23141370), 7: tr(i18n.KeyCommonActionSettings)}
	switch e.Tab {
	case 0:
		selected := musicElement{ID: -1}
		elements := e.editorElements()
		for _, v := range elements {
			if v.ID == e.Selected {
				selected = v
				break
			}
		}
		if selected.ID < 0 {
			Label(tr(i18n.KeyUiLayoutEditor6e405597), x+4, y, 12, s.OnSurfaceVariant, false, w-8)
			return y + 36
		}
		Label(selected.Label, x+4, y, 15, s.OnSurface, true, w-8)
		y += 36
		e.slider(p, tr(i18n.KeyUiLayoutEditor5f14560d), x+4, y, w-8, selected.X, 12, 388, func(v float64) { e.place(selected.ID, v, selected.Y, nil) })
		y += 68
		e.slider(p, tr(i18n.KeyUiLayoutEditorF96695fe), x+4, y, w-8, selected.Y, 12, e.maxElementY(selected.ID), func(v float64) { e.place(selected.ID, selected.X, v, nil) })
		y += 68
		if selected.Resizable {
			e.slider(p, tr(i18n.KeyUiLayoutEditor86ec1ca7), x+4, y, w-8, selected.W, 24, 376, func(v float64) { e.place(selected.ID, selected.X, selected.Y, &v) })
			y += 68
		}
		y += 16
		Label(tr(i18n.KeyUiLayoutEditor9e36bd59), x+4, y+6, 13, s.OnSurface, true, w-8)
		y += 34
		cw := (w - 8) / 2
		for i, element := range elements {
			id := element.ID
			Chip(p, tr(i18n.KeyUiLayoutEditorB0be6da4)+element.Label, x+float32(i%2)*(cw+8), y+float32(i/2)*36, cw, 30, element.Label, e.Selected == id, func() { e.Selected = id })
		}
		y += float32((len(elements)+1)/2)*36 + 18

	case 1:
		y = leafChoices(p, x, y, w, tr(i18n.KeyUiLayoutEditor1d253337), [][2]string{{tr(i18n.KeyUiLayoutEditor60f411fe), "0"}, {tr(i18n.KeyUiLayoutEditor50093247), "1"}, {tr(i18n.KeyUiLayoutEditorE97afe2b), "2"}}, itoa(e.Draft.Alignment), func(v string) { e.change(func(l *musicLayout) { l.Alignment = intValue(v) }) })
		for _, row := range []struct {
			name          string
			value, lo, hi float64
			set           func(float64)
		}{
			{tr(i18n.KeyUiLayoutEditor2a3f5ff2), e.Draft.Gap, 4, 16, func(v float64) { e.Draft.Gap = math.Round(v) }},
			{tr(i18n.KeyUiLayoutEditor5a5d7971), e.Draft.CoverSize, 40, 80, func(v float64) { e.Draft.CoverSize = math.Round(v) }},
		} {
			r := row
			e.slider(p, r.name, x+4, y, w-8, r.value, r.lo, r.hi, r.set)
			y += 72
		}
		ToggleRow(p, tr(i18n.KeyUiLayoutEditor2dfce8d0), x, y, w, tr(i18n.KeyUiLayoutEditor18d1c47b), "", e.Draft.ShowCover, func() { e.change(func(l *musicLayout) { l.ShowCover = !l.ShowCover }) })
		y += 76
	case 2:
		Label(tr(i18n.KeyUiLayoutEditorD6aec72c), x+4, y+4, 12, s.OnSurfaceVariant, false, w-8)
		y += 36
		for i, slot := range e.Draft.Modules {
			index := i
			required := slot.Kind == "header" || slot.Kind == "controls"
			Label(names[slot.Kind], x+4, y+14, 13, s.OnSurface, true, w-148)
			if !required {
				Switch(p, tr(i18n.KeyUiLayoutEditor60b8e3de)+slot.Kind, x+w-138, y+12, slot.Visible, func() { e.change(func(l *musicLayout) { l.Modules[index].Visible = !l.Modules[index].Visible }) })
			}
			for j, d := range []int{-1, 1} {
				delta := d
				Button(p, tr(i18n.KeyUiLayoutEditorDaa7c524)+slot.Kind+itoa(d), x+w-88+float32(j)*46, y+5, 40, 34, []string{"↑", "↓"}[j], "", true, !e.Pending && i+d >= 0 && i+d < len(e.Draft.Modules), func() {
					e.change(func(l *musicLayout) {
						l.Modules[index], l.Modules[index+delta] = l.Modules[index+delta], l.Modules[index]
					})
				})
			}
			y += 52
		}
	case 3:
		Label(tr(i18n.KeyUiLayoutEditor7790bf9b), x+4, y+4, 14, s.OnSurface, true, w-8)
		y += 38
		for i, id := range e.Draft.Controls {
			index, control := i, id
			Label(controlNames[id], x+4, y+10, 13, s.OnSurface, true, w-156)
			Button(p, tr(i18n.KeyUiLayoutEditorB03d8f70)+itoa(id), x+w-148, y, 52, 34, tr(i18n.KeyUiCalendarSync2f752c00), "", true, !e.Pending && id != 4, func() {
				e.change(func(l *musicLayout) { l.Controls = append(l.Controls[:index], l.Controls[index+1:]...) })
			})
			for j, d := range []int{-1, 1} {
				delta := d
				Button(p, tr(i18n.KeyUiLayoutEditorC42751d5)+itoa(control)+itoa(d), x+w-88+float32(j)*46, y, 40, 34, []string{"↑", "↓"}[j], "", true, !e.Pending && i+d >= 0 && i+d < len(e.Draft.Controls), func() {
					e.change(func(l *musicLayout) {
						l.Controls[index], l.Controls[index+delta] = l.Controls[index+delta], l.Controls[index]
					})
				})
			}
			y += 44
		}
		y += 16
		for _, id := range []int{9, 16, 3, 4, 5, 6, 7} {
			present := false
			for _, current := range e.Draft.Controls {
				if id == current {
					present = true
				}
			}
			if !present {
				control := id
				Button(p, tr(i18n.KeyUiLayoutEditor7344b3cf)+itoa(id), x, y, w, 34, tr(i18n.KeyUiFocusTodos6094191ce2)+controlNames[id], "add", true, !e.Pending, func() { e.change(func(l *musicLayout) { l.Controls = append(l.Controls, control) }) })
				y += 42
			}
		}
	case 4:
		Label(tr(i18n.KeyUiLayoutEditor8cc18397), x+4, y+8, 14, s.OnSurface, true, w-126)
		Button(p, tr(i18n.KeyUiLayoutEditor7cfa5c33), x+w-116, y, 116, 32, tr(i18n.KeyUiLayoutEditor7cfa5c33), "", true, !e.Pending, func() { e.resetLayout(true) })
		y = transportCards(p, x, y+44, w, e.Draft.TransportTheme, func(value string) {
			e.change(func(layout *musicLayout) { layout.TransportTheme = value })
		})
		thumb := e.Draft.ThumbStyle
		if !e.Draft.ThumbEnabled {
			thumb = "None"
		}
		for _, row := range []struct {
			name, value string
			options     [][2]string
			set         func(*musicLayout, string)
		}{
			{tr(i18n.KeyUiLayoutEditor75a1e503), e.Draft.BarStyle, musicBarStyles, func(l *musicLayout, v string) { l.BarStyle = v }},
			{tr(i18n.KeyUiLayoutEditorC3f6b864), thumb, layoutThumbs, (*musicLayout).selectThumb},
		} {
			r := row
			Label(r.name, x+4, y+4, 14, s.OnSurface, true, w-8)
			y += 36
			columns := min(4, max(2, int((w+8)/84)))
			cw := (w+8)/float32(columns) - 8
			for i, opt := range r.options {
				v := opt[1]
				Chip(p, tr(i18n.KeyUiLayoutEditorE5cb863b)+r.name+v, x+float32(i%columns)*(cw+8), y+float32(i/columns)*46, cw, 38, opt[0], r.value == v, func() { e.change(func(l *musicLayout) { r.set(l, v) }) })
			}
			y += float32((len(r.options)+columns-1)/columns)*46 + 16
		}
		if e.Draft.ThumbEnabled {
			ToggleRow(p, tr(i18n.KeyUiLayoutEditor7ad235a4), x, y, w, tr(i18n.KeyUiLayoutEditorD3446a59), tr(i18n.KeyUiLayoutEditorFdc34ff4), e.Draft.ThumbSpin, func() { e.change(func(l *musicLayout) { l.ThumbSpin = !l.ThumbSpin }) })
			y += 76
		}
	}
	return y
}

func intValue(s string) int {
	switch s {
	case "1":
		return 1
	case "2":
		return 2
	}
	return 0
}
