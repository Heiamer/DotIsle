// The font picker (font_picker.rs): 780×588 panel, search field, scrollable family
// list (9 rows), preview pane and the confirm/reset flow through IslandFontFamily.
// System families come from the Windows font registry (the Go side has no fontique).
package ui

import (
	"dotisle/settings/i18n"
	"slices"
	"strings"

	mygostyle "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"golang.org/x/sys/windows/registry"
)

var fontSample = tr(i18n.KeyUiFontpickerFf38c82b)

const defaultIslandFont = "Noto Sans SC"

var builtinFamilies = []string{defaultIslandFont, "Space Mono", "Doto"}

var systemFamiliesCache []string

// systemFamilies enumerates installed font family names from the registry, stripping
// style suffixes like "(TrueType)" and collapsing the bold/italic duplicates.
func systemFamilies() []string {
	if systemFamiliesCache != nil {
		return systemFamiliesCache
	}
	seen := map[string]bool{}
	for _, root := range []registry.Key{registry.LOCAL_MACHINE, registry.CURRENT_USER} {
		key, err := registry.OpenKey(root, `SOFTWARE\Microsoft\Windows NT\CurrentVersion\Fonts`,
			registry.QUERY_VALUE)
		if err != nil {
			continue
		}
		names, err := key.ReadValueNames(-1)
		_ = key.Close()
		if err != nil {
			continue
		}
		for _, name := range names {
			family := fontFamilyName(name)
			if family == "" || seen[family] {
				continue
			}
			seen[family] = true
			systemFamiliesCache = append(systemFamiliesCache, family)
		}
	}
	slices.Sort(systemFamiliesCache)
	return systemFamiliesCache
}

// fontFamilyName strips the file-style suffix and trailing style words.
func fontFamilyName(value string) string {
	for _, suffix := range []string{" (TrueType)", " (OpenType)", " (TrueType Signature)", " (PostScript)"} {
		if strings.HasSuffix(value, suffix) {
			value = strings.TrimSuffix(value, suffix)
			break
		}
	}
	// Registry names repeat the family for each style; cut at the style words.
	for _, style := range []string{" Bold", " Light", " Medium", " SemiBold", " Black", " Thin", " ExtraBold", " Italic", " Regular", " Oblique", " Bold Italic"} {
		if strings.HasSuffix(value, style) {
			value = strings.TrimSuffix(value, style)
		}
	}
	return strings.TrimSpace(value)
}

type fontPickerState struct {
	query    string
	selected string // "" means the default (Noto Sans SC)
	current  string
}

func (a *App) openFontPicker() {
	current := a.islandString("IslandFontFamily", defaultIslandFont)
	selected := current
	if current == defaultIslandFont {
		selected = ""
	}
	a.fontPicker = &fontPickerState{current: current, selected: selected}
}

func (a *App) fontPickerPreviewFamily() string {
	if a.fontPicker.selected != "" && a.fontPicker.selected != defaultIslandFont {
		return a.fontPicker.selected
	}
	if a.fontPicker.current != defaultIslandFont {
		return a.fontPicker.current
	}
	return defaultIslandFont
}

// fontPickerView renders the dialog; call from dialogViews when a.fontPicker set.
func (a *App) fontPickerView(w, h float32) {
	p := a.fontPicker
	s := &a.Palette.Scheme
	mask := ui.Box().Style(mygostyle.Width(mygostyle.Fill), mygostyle.Height(mygostyle.Fill), mygostyle.Background(AlphaCol(0, 0.5)))
	// TODO(mygo 1.0): this handler changes a.fontPicker, which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
	mask.OnClick(func() {
		a.fontPicker = nil
	})
	px, py := (w-780)/2, (h-588)/2
	overlay := Panel(&a.Palette, px, py, 780, 588, s.Surface)
	overlayStyle(overlay, &a.Palette)
	Label(tr(i18n.KeyUiFontpicker2b80cb77), px+28, py+20, 24, s.OnSurface, true, 480)
	IconButton(&a.Palette, tr(i18n.KeyUiFontpicker51faccc0), px+780-64, py+16, 44, 44, "close", false, true, func() {
		a.fontPicker = nil
	})
	Label(tr(i18n.KeyUiFontpicker8e657a15), px+28, py+58, 12, s.OnSurfaceVariant, false, 780-56)

	// Search field.
	// TODO(mygo 1.0): .Left(px + 28) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Top(py + 84) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Border(Col(s.Primary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(px+28), mygostyle.Top(py+84), mygostyle.Width(420), mygostyle.Height(46), mygostyle.Radius(12), mygostyle.Background(Col(s.High)), mygostyle.BorderWidth(2), mygostyle.BorderColor(Col(s.Primary)))
	querySig := ui.NewSignal(p.query)
	ui.Effect(func() { p.query = querySig.Get() })
	ui.TextInput(querySig).
		Placeholder(tr(i18n.KeyUiFontpicker3138e982)).Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(px+42), mygostyle.Top(py+90), mygostyle.Width(392), mygostyle.Height(34), mygostyle.FontSize(16), mygostyle.TextColor(Col(s.OnSurface)), mygostyle.Background(mygostyle.Transparent)).FocusRing(false)

	// Family list, nine visible rows with the chosen mark.
	listTop := py + 128
	listH := float32(588) - 128 - 84
	visible := 9
	rows := []string{}
	for _, family := range builtinFamilies {
		ensurePreviewFont(family)
		if p.query == "" || containsFold(family, p.query) {
			rows = append(rows, family)
		}
	}
	for _, family := range systemFamilies() {
		if family == defaultIslandFont || family == "Noto Sans SC" {
			continue
		}
		if p.query == "" || containsFold(family, p.query) {
			rows = append(rows, family)
		}
	}
	// TODO(mygo 1.0): .Left(px + 28) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Top(listTop) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	list := ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(px+28), mygostyle.Top(listTop), mygostyle.Width(420), mygostyle.Height(listH), mygostyle.Overflow(mygostyle.Clip))
	list.Children(func() {
		start := 0
		for i, family := range rows {
			if i < start {
				continue
			}
			if i-start >= visible*4 { // soft cap: the scroll container clips the rest
				break
			}
			rowY := float32(i-start) * 34
			chosen := p.selected == family
			rowBase := mygostyle.Transparent
			if chosen {
				rowBase = Col(s.SecondaryContainer)
			}
			// TODO(mygo 1.0): .Top(rowY) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			row := ui.ButtonBase().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(0), mygostyle.Top(rowY), mygostyle.Width(420), mygostyle.Height(30), mygostyle.Radius(10), mygostyle.Background(rowBase)).Label(tr(i18n.KeyUiFontpickerB4c5ebd9) + family)
			hoverLayer(&row, rowBase, s.OnSurface, true)
			// TODO(mygo 1.0): this handler changes p.selected, which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
			row.OnClick(func() {
				p.selected = family
			})
			ink := s.OnSurface
			if chosen {
				ink = s.OnSecondaryContainer
			}
			row.Children(func() {
				Label(family, 14, 7, 15, ink, chosen, 380)
				// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
				if chosen {
					if svg := Symbol("check"); svg != nil {
						// TODO(mygo 1.0): .TextColor(Col(s.Primary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
						ui.Icon(svg).Style(mygostyle.FontSize(16), mygostyle.TextColor(Col(s.Primary)), mygostyle.Position(mygostyle.Absolute), mygostyle.Left(392), mygostyle.Top(8))
					}
				}
			})
		}
	})
	if len(rows) == 0 {
		Label(tr(i18n.KeyUiFontpickerBf4326fb), px+42, listTop+10, 14, s.OnSurfaceVariant, false, 392)
	}

	// Preview pane.
	family := a.fontPickerPreviewFamily()
	ensurePreviewFont(family)
	rx := px + 472
	rw := float32(780) - 500
	Label(tr(i18n.KeyUiFontpickerDe61aa8e), rx, py+84, 13, s.OnSurfaceVariant, true, rw)
	Panel(&a.Palette, rx, py+104, rw, 176, s.Container)
	// TODO(mygo 1.0): .Left(rx + 14) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Top(py + 122) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(rx+14), mygostyle.Top(py+122), mygostyle.Width(rw-28), mygostyle.Height(44), mygostyle.Radius(10), mygostyle.Background(Col(s.High))).Children(func() {
		ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(12), mygostyle.Top(0), mygostyle.Width(rw-52), mygostyle.Height(44), mygostyle.Justify(mygostyle.Center), mygostyle.Align(mygostyle.Center)).Children(func() {
			// TODO(mygo 1.0): .Font(family) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Font(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .TextColor(Col(s.OnSurface)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Text(fontSample).Style(mygostyle.Font(family), mygostyle.FontSize(19), mygostyle.TextColor(Col(s.OnSurface)), mygostyle.SingleLine(true))
		})
	})
	Label(tr(i18n.KeyUiFontpickerC94a5b55), rx+14, py+180, 11, s.OnSurfaceVariant, false, rw-28)
	name := p.selected
	if name == "" {
		name = map[bool]string{true: p.current, false: tr(i18n.KeyUiFontpicker622e51a5)}[p.current != defaultIslandFont]
	}
	// TODO(mygo 1.0): .Left(rx + 14) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Top(py + 204) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(rx+14), mygostyle.Top(py+204), mygostyle.Width(rw-28), mygostyle.Height(40)).Children(func() {
		CenteredText(name, 0, 0, rw-28, 40, 22, s.Primary, true)
	})
	Label(tr(i18n.KeyUiFontpicker98231940), rx+14, py+246, 11, s.OnSurfaceVariant, false, rw-28)
	Label(tr(i18n.KeyUiFontpickerAb8ed015), rx, py+300, 11, s.OnSurfaceVariant, false, rw)
	if p.selected != "" {
		Label(tr(i18n.KeyUiFontpickerB3d029c0), rx, py+320, 11, s.OnSurfaceVariant, false, rw)
	}

	// Actions: reset / cancel / confirm (font_picker.rs panel tail).
	Button(&a.Palette, tr(i18n.KeyUiCoui20A191935b), px+28, py+588-62, 150, 44, tr(i18n.KeyUiCoui20A191935b), "", true, true, func() {
		a.pushNative("IslandFontFamily", defaultIslandFont)
		a.pushToast(tr(i18n.KeyUiFontpickerE71efb58))
		a.fontPicker = nil
	})
	Button(&a.Palette, tr(i18n.KeyUiBackupPanel4d0b4688), px+780-256, py+588-62, 100, 44, tr(i18n.KeyUiBackupPanel4d0b4688), "", true, true, func() {
		a.fontPicker = nil
	})
	Button(&a.Palette, tr(i18n.KeyUiFontpickerB51b16de), px+780-142, py+588-62, 114, 44, tr(i18n.KeyUiFontpickerB51b16de), "", false,
		p.selected != "", func() {
			a.pushNative("IslandFontFamily", p.selected)
			a.pushToast(tr(i18n.KeyUiFontpicker85560a99) + p.selected)
			a.fontPicker = nil
		})
}
