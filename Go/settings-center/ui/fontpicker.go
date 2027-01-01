// The font picker (font_picker.rs): 780×588 panel, search field, scrollable family
// list (9 rows), preview pane and the confirm/reset flow through IslandFontFamily.
// System families come from the Windows font registry (the Go side has no fontique).
package ui

import (
	"slices"
	"strings"

	mygostyle "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"golang.org/x/sys/windows/registry"
)

const fontSample = "海边来信 · 让好音乐陪你"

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
	querySig *ui.Signal[string]
	scroll   *ui.ScrollState
	selected string // "" means the default (Noto Sans SC)
	current  string
}

func (a *App) openFontPicker() {
	current := a.islandString("IslandFontFamily", defaultIslandFont)
	selected := current
	if current == defaultIslandFont {
		selected = ""
	}
	a.fontPicker = &fontPickerState{
		current:  current,
		selected: selected,
		querySig: ui.NewSignal(""),
		scroll:   ui.NewScrollState(),
	}
	a.requestRebuild()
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
	if p.querySig == nil {
		p.querySig = ui.NewSignal(p.query)
	}
	if p.scroll == nil {
		p.scroll = ui.NewScrollState()
	}
	s := &a.Palette.Scheme
	mask := ui.Box().Key("font-picker-mask").Style(mygostyle.Width(mygostyle.Fill), mygostyle.Height(mygostyle.Fill), mygostyle.Background(AlphaCol(0, 0.5)))
	mask.OnClick(func() {
		a.fontPicker = nil
		a.requestRebuild()
	})
	px, py := (w-780)/2, (h-588)/2
	overlay := Panel(&a.Palette, px, py, 780, 588, s.Surface)
	overlayStyle(overlay, &a.Palette)
	Label("选择字体 · 灵动岛", px+28, py+20, 24, s.OnSurface, true, 480)
	IconButton(&a.Palette, "取消选择字体", px+780-64, py+16, 44, 44, "close", false, true, func() {
		a.fontPicker = nil
		a.requestRebuild()
	})
	Label("搜索本机已安装的字体；选中后先预览，确认才会应用。", px+28, py+58, 12, s.OnSurfaceVariant, false, 780-56)

	// Search field (persistent Signal + stable Key to preserve focus & IME across rebuilds).
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(px+28), mygostyle.Top(py+84), mygostyle.Width(420), mygostyle.Height(46), mygostyle.Radius(12), mygostyle.Background(Col(s.High)), mygostyle.BorderWidth(2), mygostyle.BorderColor(Col(s.Primary)))
	if p.querySig.Peek() != p.query {
		p.querySig.Set(p.query)
	}
	ui.Effect(func() {
		next := p.querySig.Get()
		if next != p.query {
			p.query = next
			p.scroll.ScrollTo(0, 0)
			a.requestRebuild()
		}
	})
	ui.TextInput(p.querySig).Key("font-picker-query").
		Placeholder("搜索字体名称").Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(px+42), mygostyle.Top(py+90), mygostyle.Width(392), mygostyle.Height(34), mygostyle.FontSize(16), mygostyle.TextColor(Col(s.OnSurface)), mygostyle.Background(mygostyle.Transparent)).FocusRing(false).Label("搜索字体名称")

	// Scrollable family list with all matching rows.
	listTop := py + 138
	listH := float32(588) - 138 - 84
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
	list := ui.ScrollView().Key("font-picker-list").TrackScroll(p.scroll).Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(px+28), mygostyle.Top(listTop), mygostyle.Width(420), mygostyle.Height(listH))
	if a.Win != nil {
		attachSmoothWheel(&list, p.scroll, 2.2)
	}
	list.Children(func() {
		const rowStep float32 = 34
		for i, family := range rows {
			fam := family
			rowY := float32(i) * rowStep
			chosen := p.selected == fam
			rowBase := mygostyle.Transparent
			if chosen {
				rowBase = Col(s.SecondaryContainer)
			}
			row := ui.ButtonBase().Key("font-picker-row-"+fam).Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(0), mygostyle.Top(rowY), mygostyle.Width(408), mygostyle.Height(30), mygostyle.Radius(10), mygostyle.Background(rowBase)).Label("字体 " + fam)
			hoverLayer(&row, rowBase, s.OnSurface, true)
			row.OnClick(func() {
				p.selected = fam
				a.requestRebuild()
			})
			ink := s.OnSurface
			if chosen {
				ink = s.OnSecondaryContainer
			}
			row.Children(func() {
				Label(fam, 14, 7, 15, ink, chosen, 370)
				if chosen {
					if svg := Symbol("check"); svg != nil {
						ui.Icon(svg).Style(mygostyle.FontSize(16), mygostyle.TextColor(Col(s.Primary)), mygostyle.Position(mygostyle.Absolute), mygostyle.Left(380), mygostyle.Top(8))
					}
				}
			})
		}
		if len(rows) > 0 {
			ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(0), mygostyle.Top(float32(len(rows))*rowStep), mygostyle.Width(1), mygostyle.Height(4)).IgnoreInput(true)
		}
	})
	if len(rows) == 0 {
		Label("没有匹配的字体", px+42, listTop+10, 14, s.OnSurfaceVariant, false, 392)
	}

	// Preview pane.
	family := a.fontPickerPreviewFamily()
	ensurePreviewFont(family)
	rx := px + 472
	rw := float32(780) - 500
	Label("预览", rx, py+84, 13, s.OnSurfaceVariant, true, rw)
	Panel(&a.Palette, rx, py+104, rw, 176, s.Container)
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(rx+14), mygostyle.Top(py+122), mygostyle.Width(rw-28), mygostyle.Height(44), mygostyle.Radius(10), mygostyle.Background(Col(s.High))).Children(func() {
		ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(12), mygostyle.Top(0), mygostyle.Width(rw-52), mygostyle.Height(44), mygostyle.Justify(mygostyle.Center), mygostyle.Align(mygostyle.Center)).Children(func() {
			ui.Text(fontSample).Style(mygostyle.Font(family), mygostyle.FontSize(19), mygostyle.TextColor(Col(s.OnSurface)), mygostyle.SingleLine(true))
		})
	})
	Label("示例文字", rx+14, py+180, 11, s.OnSurfaceVariant, false, rw-28)
	name := p.selected
	if name == "" {
		name = map[bool]string{true: p.current, false: "默认字体"}[p.current != defaultIslandFont]
	}
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(rx+14), mygostyle.Top(py+204), mygostyle.Width(rw-28), mygostyle.Height(40)).Children(func() {
		CenteredText(name, 0, 0, rw-28, 40, 22, s.Primary, true)
	})
	Label("字体名称", rx+14, py+246, 11, s.OnSurfaceVariant, false, rw-28)
	Label("选择只会预览；点确认更换后才会应用到灵动岛。", rx, py+300, 11, s.OnSurfaceVariant, false, rw)
	if p.selected != "" {
		Label("确认后会立即重新排版展开卡片与胶囊。", rx, py+320, 11, s.OnSurfaceVariant, false, rw)
	}

	// Actions: reset / cancel / confirm (font_picker.rs panel tail).
	Button(&a.Palette, "恢复默认", px+28, py+588-62, 150, 44, "恢复默认", "", true, true, func() {
		a.pushNative("IslandFontFamily", defaultIslandFont)
		a.pushToast("已恢复默认字体")
		a.fontPicker = nil
		a.requestRebuild()
	})
	Button(&a.Palette, "取消", px+780-256, py+588-62, 100, 44, "取消", "", true, true, func() {
		a.fontPicker = nil
		a.requestRebuild()
	})
	Button(&a.Palette, "确认更换", px+780-142, py+588-62, 114, 44, "确认更换", "", false,
		p.selected != "", func() {
			a.pushNative("IslandFontFamily", p.selected)
			a.pushToast("灵动岛字体已切换为 " + p.selected)
			a.fontPicker = nil
			a.requestRebuild()
		})
}
