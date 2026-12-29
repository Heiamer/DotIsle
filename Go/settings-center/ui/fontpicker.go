// The font picker (font_picker.rs): 780×588 panel, search field, scrollable family
// list (9 rows), preview pane and the confirm/reset flow through IslandFontFamily.
// System families come from the Windows font registry (the Go side has no fontique).
package ui

import (
	"slices"
	"strings"

	"dotisle/settings/ui/core"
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
	selected string // "" means the default (Noto Sans SC)
	current  string
	querySig *ui.Signal[string]
	scroll   ui.ScrollState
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
	if p == nil {
		return
	}
	if p.querySig == nil {
		p.querySig = ui.NewSignal(p.query)
	}
	s := &a.Palette.Scheme
	lay := core.ComputeFontPickerLayout(w, h)
	px, py, pw, ph := lay.PanelX, lay.PanelY, lay.PanelW, lay.PanelH

	dismiss := func() {
		a.fontPicker = nil
		a.requestRebuild()
	}

	mask := ui.Box().Key("font-picker-mask").Style(mygostyle.Width(mygostyle.Fill), mygostyle.Height(mygostyle.Fill), mygostyle.Background(AlphaCol(0, 0.5)))
	mask.OnClick(dismiss)
	overlay := Panel(&a.Palette, px, py, pw, ph, s.Surface)
	overlayStyle(overlay, &a.Palette)
	overlay.OnClick(func() {})
	Label("选择字体 · 灵动岛", px+28, py+20, 24, s.OnSurface, true, max(float32(180), pw-110))
	IconButton(&a.Palette, "取消选择字体", px+pw-64, py+16, 44, 44, "close", false, true, dismiss)
	Label("搜索本机已安装的字体；选中后先预览，确认才会应用。", px+28, py+58, 12, s.OnSurfaceVariant, false, max(float32(180), pw-56))

	// 搜索框（底边与列表顶边保持 10px 清晰间距，彻底消除重叠）。
	ui.Box().Style(
		mygostyle.Position(mygostyle.Absolute),
		mygostyle.Left(lay.SearchX), mygostyle.Top(lay.SearchY),
		mygostyle.Width(lay.SearchW), mygostyle.Height(lay.SearchH),
		mygostyle.Radius(12), mygostyle.Background(Col(s.High)),
		mygostyle.BorderWidth(2), mygostyle.BorderColor(Col(s.Primary)),
	)
	ui.Effect(func() {
		if v := p.querySig.Get(); v != p.query {
			p.query = v
			a.requestRebuild()
		}
	})
	ui.TextInput(p.querySig).
		Placeholder("搜索字体名称").
		Style(
			mygostyle.Position(mygostyle.Absolute),
			mygostyle.Left(lay.SearchX+14), mygostyle.Top(lay.SearchY+6),
			mygostyle.Width(max(float32(120), lay.SearchW-28)), mygostyle.Height(34),
			mygostyle.FontSize(16), mygostyle.TextColor(Col(s.OnSurface)), mygostyle.Background(mygostyle.Transparent),
		).FocusRing(false)

	// 字体列表：接入真正的 ui.ScrollView 与持久化 ScrollState，移除硬裁剪上限，全部本机字体均可滚动访问。
	for _, family := range builtinFamilies {
		ensurePreviewFont(family)
	}
	rows := core.FilterFontFamilies(builtinFamilies, systemFamilies(), defaultIslandFont, p.query)
	totalListH := max(lay.ListH, float32(len(rows))*lay.RowPitch+4)
	ui.ScrollView().Key("font-picker-list").Scrollbars(true).
		Style(
			mygostyle.Position(mygostyle.Absolute),
			mygostyle.Left(lay.ListX), mygostyle.Top(lay.ListY),
			mygostyle.Width(lay.ListW), mygostyle.Height(lay.ListH),
		).
		TrackScroll(ensureScroll(&p.scroll)).
		Children(func() {
			ui.Box().Style(mygostyle.Width(lay.ListW), mygostyle.Height(totalListH)).Children(func() {
				rowW := max(float32(140), lay.ListW-10)
				for i, family := range rows {
					fam := family
					rowY := float32(i) * lay.RowPitch
					chosen := p.selected == fam
					rowBase := mygostyle.Transparent
					if chosen {
						rowBase = Col(s.SecondaryContainer)
					}
					row := ui.ButtonBase().Key("font-row-"+fam).Style(
						mygostyle.Position(mygostyle.Absolute),
						mygostyle.Left(0), mygostyle.Top(rowY),
						mygostyle.Width(rowW), mygostyle.Height(lay.RowHeight),
						mygostyle.Radius(10), mygostyle.Background(rowBase),
						mygostyle.Cursor(mygostyle.CursorPointer),
					).Label("字体 " + fam)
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
						Label(fam, 14, 7, 15, ink, chosen, max(float32(80), rowW-44))
						if chosen {
							if svg := Symbol("check"); svg != nil {
								ui.Icon(svg).Style(mygostyle.FontSize(16), mygostyle.TextColor(Col(s.Primary)), mygostyle.Position(mygostyle.Absolute), mygostyle.Left(rowW-28), mygostyle.Top(8))
							}
						}
					})
				}
			})
		})
	if len(rows) == 0 {
		Label("没有匹配的字体", lay.ListX+14, lay.ListY+10, 14, s.OnSurfaceVariant, false, max(float32(120), lay.ListW-28))
	}

	// 预览区。
	family := a.fontPickerPreviewFamily()
	ensurePreviewFont(family)
	rx := lay.PreviewX
	rw := lay.PreviewW
	Label("预览", rx, lay.SearchY, 13, s.OnSurfaceVariant, true, rw)
	Panel(&a.Palette, rx, lay.SearchY+20, rw, 176, s.Container)
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(rx+14), mygostyle.Top(lay.SearchY+38), mygostyle.Width(max(float32(80), rw-28)), mygostyle.Height(44), mygostyle.Radius(10), mygostyle.Background(Col(s.High))).Children(func() {
		ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(12), mygostyle.Top(0), mygostyle.Width(max(float32(60), rw-52)), mygostyle.Height(44), mygostyle.Justify(mygostyle.Center), mygostyle.Align(mygostyle.Center)).Children(func() {
			ui.Text(fontSample).Style(mygostyle.Font(family), mygostyle.FontSize(19), mygostyle.TextColor(Col(s.OnSurface)), mygostyle.SingleLine(true))
		})
	})
	Label("示例文字", rx+14, lay.SearchY+96, 11, s.OnSurfaceVariant, false, max(float32(80), rw-28))
	name := p.selected
	if name == "" {
		name = map[bool]string{true: p.current, false: "默认字体"}[p.current != defaultIslandFont]
	}
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(rx+14), mygostyle.Top(lay.SearchY+120), mygostyle.Width(max(float32(80), rw-28)), mygostyle.Height(40)).Children(func() {
		CenteredText(name, 0, 0, max(float32(80), rw-28), 40, 22, s.Primary, true)
	})
	Label("字体名称", rx+14, lay.SearchY+162, 11, s.OnSurfaceVariant, false, max(float32(80), rw-28))
	Label("选择只会预览；点确认更换后才会应用到灵动岛。", rx, lay.SearchY+216, 11, s.OnSurfaceVariant, false, rw)
	if p.selected != "" {
		Label("确认后会立即重新排版展开卡片与胶囊。", rx, lay.SearchY+236, 11, s.OnSurfaceVariant, false, rw)
	}

	// 底部操作按钮。
	Button(&a.Palette, "恢复默认", px+28, lay.ActionsTopY, 150, 44, "恢复默认", "", true, true, func() {
		a.pushNative("IslandFontFamily", defaultIslandFont)
		a.pushToast("已恢复默认字体")
		dismiss()
	})
	Button(&a.Palette, "取消", px+pw-256, lay.ActionsTopY, 100, 44, "取消", "", true, true, dismiss)
	Button(&a.Palette, "确认更换", px+pw-142, lay.ActionsTopY, 114, 44, "确认更换", "", false,
		p.selected != "", func() {
			a.pushNative("IslandFontFamily", p.selected)
			a.pushToast("灵动岛字体已切换为 " + p.selected)
			dismiss()
		})
}
