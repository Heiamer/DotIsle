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
	selected string // "" means the default (Noto Sans SC)
	current  string
	scroll   *ui.ScrollState
}

func (a *App) openFontPicker() {
	current := a.islandString("IslandFontFamily", defaultIslandFont)
	selected := current
	if current == defaultIslandFont {
		selected = ""
	}
	a.fontPicker = &fontPickerState{current: current, selected: selected, scroll: ui.NewScrollState()}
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
	if p.scroll == nil {
		p.scroll = ui.NewScrollState()
	}
	s := &a.Palette.Scheme
	closePicker := func() {
		a.fontPicker = nil
		a.requestRebuild()
	}
	ui.Overlay(func() {
		mask := ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(0), mygostyle.Top(0), mygostyle.Width(mygostyle.Fill), mygostyle.Height(mygostyle.Fill), mygostyle.Background(AlphaCol(0, 0.5)))
		mask.OnClick(closePicker)

		dw := min(float32(780), max(float32(520), w-40))
		dh := min(float32(588), max(float32(420), h-40))
		px, py := (w-dw)/2, (h-dh)/2
		dialog := ui.Box().Key("font-picker-dialog").Modal().Role(ui.RoleDialog).Label("选择字体 · 灵动岛").Focusable().
			Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(px), mygostyle.Top(py), mygostyle.Width(dw), mygostyle.Height(dh), mygostyle.Background(Col(s.Surface)))
		overlayStyle(&dialog, &a.Palette)
		dialog.OverlayShortcut(0, ui.KeyEscape, closePicker)
		dialog.Children(func() {
			Label("选择字体 · 灵动岛", 28, 20, 24, s.OnSurface, true, dw-110).Role(ui.RoleHeading).Level(2)
			IconButton(&a.Palette, "取消选择字体", dw-64, 16, 44, 44, "close", false, true, closePicker)
			Label("搜索本机已安装的字体；选中后先预览，确认才会应用。", 28, 58, 12, s.OnSurfaceVariant, false, dw-56)

			// Search field.
			listW := min(float32(420), dw*0.54)
			ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(28), mygostyle.Top(84), mygostyle.Width(listW), mygostyle.Height(46), mygostyle.Radius(12), mygostyle.Background(Col(s.High)), mygostyle.BorderWidth(2), mygostyle.BorderColor(Col(s.Primary)))
			querySig := ui.NewSignal(p.query)
			ui.Effect(func() {
				if v := querySig.Get(); v != p.query {
					p.query = v
					a.requestRebuild()
				}
			})
			ui.TextInput(querySig).
				Label("搜索字体名称").
				Placeholder("搜索字体名称").
				Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(42), mygostyle.Top(90), mygostyle.Width(listW-28), mygostyle.Height(34), mygostyle.FontSize(16), mygostyle.TextColor(Col(s.OnSurface)), mygostyle.Background(mygostyle.Transparent))

			// Family list, scrollable with keyboard navigation.
			listTop := float32(138)
			listH := max(float32(120), dh-listTop-84)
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
			const rowStep float32 = 34
			selectByIndex := func(next int) {
				if len(rows) == 0 {
					return
				}
				if next < 0 {
					next = 0
				}
				if next >= len(rows) {
					next = len(rows) - 1
				}
				p.selected = rows[next]
				targetY := float32(next) * rowStep
				if targetY < p.scroll.Y() {
					p.scroll.ScrollTo(0, targetY)
				} else if targetY+rowStep > p.scroll.Y()+listH {
					p.scroll.ScrollTo(0, targetY+rowStep-listH)
				}
				a.requestRebuild()
			}
			list := ui.ScrollView().TrackScroll(p.scroll).Key("font-picker-list").Role(ui.RoleListBox).Label("可选字体列表").
				Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(28), mygostyle.Top(listTop), mygostyle.Width(listW), mygostyle.Height(listH))
			list.Children(func() {
				contentH := max(listH, float32(len(rows))*rowStep)
				ui.Box().Style(mygostyle.Width(listW), mygostyle.Height(contentH)).Children(func() {
					for i, family := range rows {
						idx := i
						fam := family
						rowY := float32(i) * rowStep
						chosen := p.selected == fam
						rowBase := mygostyle.Transparent
						if chosen {
							rowBase = Col(s.SecondaryContainer)
						}
						row := ui.ButtonBase().Key("font-opt-"+fam).Role(ui.RoleOption).AccessSelected(chosen).
							Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(0), mygostyle.Top(rowY), mygostyle.Width(listW-4), mygostyle.Height(30), mygostyle.Radius(10), mygostyle.Background(rowBase)).
							Label("字体 " + fam)
						hoverLayer(&row, rowBase, s.OnSurface, true)
						row.OnClick(func() {
							p.selected = fam
							a.requestRebuild()
						})
						row.OnKey(func(ev ui.KeyEvent) bool {
							switch ev.Key {
							case ui.KeyUp:
								selectByIndex(idx - 1)
								return true
							case ui.KeyDown:
								selectByIndex(idx + 1)
								return true
							case ui.KeyHome:
								selectByIndex(0)
								return true
							case ui.KeyEnd:
								selectByIndex(len(rows) - 1)
								return true
							case ui.KeyPageUp:
								selectByIndex(idx - 6)
								return true
							case ui.KeyPageDown:
								selectByIndex(idx + 6)
								return true
							case ui.KeyEnter, ui.KeySpace:
								p.selected = fam
								a.requestRebuild()
								return true
							}
							return false
						})
						ink := s.OnSurface
						if chosen {
							ink = s.OnSecondaryContainer
						}
						row.Children(func() {
							Label(fam, 14, 7, 15, ink, chosen, listW-44)
							if chosen {
								if svg := Symbol("check"); svg != nil {
									ui.Icon(svg).Style(mygostyle.FontSize(16), mygostyle.TextColor(Col(s.Primary)), mygostyle.Position(mygostyle.Absolute), mygostyle.Left(listW-32), mygostyle.Top(8))
								}
							}
						})
					}
				})
			})
			if len(rows) == 0 {
				Label("没有匹配的字体", 42, listTop+10, 14, s.OnSurfaceVariant, false, listW-28)
			}

			// Preview pane.
			family := a.fontPickerPreviewFamily()
			ensurePreviewFont(family)
			rx := 28 + listW + 24
			rw := max(float32(180), dw-rx-28)
			Label("预览", rx, 84, 13, s.OnSurfaceVariant, true, rw)
			Panel(&a.Palette, rx, 104, rw, 176, s.Container)
			ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(rx+14), mygostyle.Top(122), mygostyle.Width(rw-28), mygostyle.Height(44), mygostyle.Radius(10), mygostyle.Background(Col(s.High))).Children(func() {
				ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(12), mygostyle.Top(0), mygostyle.Width(rw-52), mygostyle.Height(44), mygostyle.Justify(mygostyle.Center), mygostyle.Align(mygostyle.Center)).Children(func() {
					ui.Text(fontSample).Style(mygostyle.Font(family), mygostyle.FontSize(19), mygostyle.TextColor(Col(s.OnSurface)), mygostyle.SingleLine(true))
				})
			})
			Label("示例文字", rx+14, 180, 11, s.OnSurfaceVariant, false, rw-28)
			name := p.selected
			if name == "" {
				name = map[bool]string{true: p.current, false: "默认字体"}[p.current != defaultIslandFont]
			}
			ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(rx+14), mygostyle.Top(204), mygostyle.Width(rw-28), mygostyle.Height(40)).Children(func() {
				CenteredText(name, 0, 0, rw-28, 40, 22, s.Primary, true)
			})
			Label("字体名称", rx+14, 246, 11, s.OnSurfaceVariant, false, rw-28)
			Label("选择只会预览；点确认更换后才会应用到灵动岛。", rx, 300, 11, s.OnSurfaceVariant, false, rw)
			if p.selected != "" {
				Label("确认后会立即重新排版展开卡片与胶囊。", rx, 320, 11, s.OnSurfaceVariant, false, rw)
			}

			// Actions: reset / cancel / confirm (font_picker.rs panel tail).
			Button(&a.Palette, "恢复默认", 28, dh-62, 150, 44, "恢复默认", "", true, true, func() {
				a.pushNative("IslandFontFamily", defaultIslandFont)
				a.pushToast("已恢复默认字体")
				closePicker()
			})
			Button(&a.Palette, "取消", dw-256, dh-62, 100, 44, "取消", "", true, true, closePicker)
			Button(&a.Palette, "确认更换", dw-142, dh-62, 114, 44, "确认更换", "", false,
				p.selected != "", func() {
					a.pushNative("IslandFontFamily", p.selected)
					a.pushToast("灵动岛字体已切换为 " + p.selected)
					closePicker()
				})
		})
	})
}
