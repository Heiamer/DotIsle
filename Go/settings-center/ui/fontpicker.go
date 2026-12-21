// The font picker (font_picker.rs): 780×588 panel, search field, scrollable family
// list (9 rows), preview pane and the confirm/reset flow through IslandFontFamily.
// System families come from the Windows font registry (the Go side has no fontique).
package ui

import (
	"slices"
	"strings"

	"dotisle/settings/i18n"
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
	query     string
	lastQuery string
	selected  string // "" means the default (Noto Sans SC)
	current   string
	active    int
	scroll    ui.ScrollState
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

func fontPickerRows(query string) []string {
	rows := []string{}
	for _, family := range builtinFamilies {
		ensurePreviewFont(family)
		if query == "" || containsFold(family, query) {
			rows = append(rows, family)
		}
	}
	for _, family := range systemFamilies() {
		if family == defaultIslandFont || family == "Noto Sans SC" {
			continue
		}
		if query == "" || containsFold(family, query) {
			rows = append(rows, family)
		}
	}
	return rows
}

// fontPickerView renders the modal dialog; call from dialogViews when a.fontPicker set.
func (a *App) fontPickerView(c *ui.Context, w, h float32) {
	p := a.fontPicker
	s := &a.Palette.Scheme
	ringColor := paletteFocusRingColor(&a.Palette)
	dw := min(float32(780), max(float32(360), w-32))
	dh := min(float32(588), max(float32(420), h-32))
	narrow := dw < 640
	const listTop, rowPitch float32 = 138, 34
	listW := float32(420)
	listH := max(float32(160), dh-listTop-76)
	if narrow {
		listW = dw - 56
		listH = max(float32(140), dh-listTop-214)
	}
	const pageStep = 9

	open := true
	ui.DialogBase(c, &open, func(backdrop, panel ui.Element) {
		backdrop.Background(AlphaCol(0, 0.5))
		panel.Key("font-picker-dialog").Width(dw).Height(dh).Label("选择字体 · 灵动岛")
		overlayStyle(&panel, &a.Palette)
		panel.Children(func() {
			Label(c, "选择字体 · 灵动岛", 28, 20, 24, s.OnSurface, true, dw-100)
			IconButton(c, &a.Palette, "取消选择字体", dw-64, 16, 44, 44, "close", false, true, func() {
				open = false
			})
			Label(c, "搜索本机已安装的字体；方向键浏览，回车选中预览，确认后应用。", 28, 58, 12, s.OnSurfaceVariant, false, dw-56)

			// Search field with outer-shell focus ring.
			searchShell := ui.Box(c).Key("font-search-shell").Absolute().Left(28).Top(84).Width(listW).Height(46).
				Radius(12).Background(Col(s.High)).Border(1, AlphaCol(s.OnSurface, 0.14)).IgnoreInput(true)

			rows := fontPickerRows(p.query)
			handleNav := func(key ui.Key, mods ui.Modifiers, currentRows []string) bool {
				next, moved, activate := listKeyStep(key, mods, p.active, len(currentRows), pageStep)
				if moved {
					p.active = next
					ensureListRowVisible(&p.scroll, p.active, rowPitch, listH)
					c.AnimationFrame()
					return true
				}
				if activate && len(currentRows) > 0 {
					idx := min(max(0, p.active), len(currentRows)-1)
					p.selected = currentRows[idx]
					c.AnimationFrame()
					return true
				}
				return false
			}

			searchInput := ui.TextInput(c.Key("font-search-input"), &p.query).Absolute().Left(42).Top(90).Width(listW-28).Height(34).
				FontSize(16).TextColor(Col(s.OnSurface)).Placeholder("搜索字体名称").
				Background(ui.Transparent).Border(0, ui.Transparent).AutoFocus().Label("搜索字体名称").
				OnTextKey(func(k ui.TextKey) bool {
					if k.Text() != p.query {
						p.query = k.Text()
						p.lastQuery = p.query
						p.active = 0
						p.scroll = ui.ScrollState{}
					}
					return handleNav(k.Key, k.Mods, fontPickerRows(p.query))
				})
			applyRecessedInputFocusRing(&searchShell, &searchInput, ringColor, false)

			if p.query != p.lastQuery {
				p.lastQuery = p.query
				p.active = 0
				p.scroll = ui.ScrollState{}
				rows = fontPickerRows(p.query)
			}
			if len(rows) > 0 {
				if p.active < 0 {
					p.active = 0
				}
				if p.active >= len(rows) {
					p.active = len(rows) - 1
				}
			} else {
				p.active = 0
			}

			// Scrollable family list backed by ui.ScrollState (all installed fonts reachable).
			list := ui.Scroll(c).Key("font-picker-list").Absolute().Left(28).Top(listTop).Width(listW).Height(listH).
				TrackScroll(&p.scroll).Label("字体列表").HandleInput(func(ev ui.InputEvent) bool {
				if ev.Kind != ui.InputKeyDown {
					return false
				}
				return handleNav(ev.Key, ev.Mods, rows)
			})
			list.Children(func() {
				contentH := max(listH, float32(len(rows))*rowPitch)
				ui.Box(c).Width(listW).Height(contentH).Children(func() {
					for i, family := range rows {
						idx := i
						fam := family
						rowY := float32(i) * rowPitch
						chosen := p.selected == fam
						highlighted := i == p.active
						rowBase := ui.Transparent
						if chosen {
							rowBase = Col(s.SecondaryContainer)
						} else if highlighted {
							rowBase = AlphaCol(s.OnSurface, 0.06)
						}
						row := ui.ButtonBase(c).Key("font-row-" + fam).Absolute().Left(0).Top(rowY).Width(listW).Height(30).
							Radius(10).Background(rowBase).Label("字体 " + fam)
						applyFocusRing(&row, ringColor, 1)
						hoverLayer(&row, rowBase, s.OnSurface, true)
						row.HandleInput(func(ev ui.InputEvent) bool {
							if ev.Kind != ui.InputKeyDown {
								return false
							}
							if ev.Key == ui.KeyEnter && ev.Mods == 0 {
								p.active = idx
								p.selected = fam
								c.AnimationFrame()
								return true
							}
							return handleNav(ev.Key, ev.Mods, rows)
						})
						if row.Clicked() {
							p.active = idx
							p.selected = fam
						}
						ink := s.OnSurface
						if chosen {
							ink = s.OnSecondaryContainer
						}
						row.Children(func() {
							Label(c, fam, 14, 7, 15, ink, chosen || highlighted, listW-40)
							if chosen {
								if svg := Symbol("check"); svg != nil {
									ui.Icon(c, svg).FontSize(16).TextColor(Col(s.Primary)).
										Absolute().Left(listW - 28).Top(8)
								}
							}
						})
					}
				})
			})
			if len(rows) == 0 {
				Label(c, "没有匹配的字体", 42, listTop+10, 14, s.OnSurfaceVariant, false, listW-28)
			}

			// Preview pane.
			family := a.fontPickerPreviewFamily()
			ensurePreviewFont(family)
			name := p.selected
			if name == "" {
				name = map[bool]string{true: p.current, false: "默认字体"}[p.current != defaultIslandFont]
			}
			if narrow {
				py := listTop + listH + 12
				rw := dw - 56
				Panel(c, &a.Palette, 28, py, rw, 122, s.Container)
				ui.Box(c).Absolute().Left(42).Top(py + 14).Width(rw - 28).Height(44).
					Radius(10).Background(Col(s.High)).Children(func() {
					ui.Box(c).Absolute().Left(12).Top(0).Width(rw - 52).Height(44).Justify(ui.Center).AlignItems(ui.Center).Children(func() { ui.Text(c, fontSample).Font(family).FontSize(19).TextColor(Col(s.OnSurface)).SingleLine() })
				})
				ui.Box(c).Absolute().Left(42).Top(py + 68).Width(rw - 28).Height(38).Children(func() {
					CenteredText(c, name, 0, 0, rw-28, 38, 18, s.Primary, true)
				})
				Button(c, &a.Palette, "恢复默认", 28, dh-62, 124, 44, "恢复默认", "", true, true, func() {
					a.pushNative("IslandFontFamily", defaultIslandFont)
					a.pushToast("已恢复默认字体")
					open = false
				})
				Button(c, &a.Palette, "取消", dw-224, dh-62, 84, 44, "取消", "", true, true, func() {
					open = false
				})
				Button(c, &a.Palette, "确认更换", dw-132, dh-62, 104, 44, "确认更换", "", false,
					p.selected != "", func() {
						a.pushNative("IslandFontFamily", p.selected)
						a.pushToast(i18n.Tf("center.toast.island_font_switched", p.selected))
						open = false
					})
			} else {
				rx := float32(472)
				rw := dw - 500
				Label(c, "预览", rx, 84, 13, s.OnSurfaceVariant, true, rw)
				Panel(c, &a.Palette, rx, 104, rw, 176, s.Container)
				ui.Box(c).Absolute().Left(rx + 14).Top(122).Width(rw - 28).Height(44).
					Radius(10).Background(Col(s.High)).Children(func() {
					ui.Box(c).Absolute().Left(12).Top(0).Width(rw - 52).Height(44).Justify(ui.Center).AlignItems(ui.Center).Children(func() { ui.Text(c, fontSample).Font(family).FontSize(19).TextColor(Col(s.OnSurface)).SingleLine() })
				})
				Label(c, "示例文字", rx+14, 180, 11, s.OnSurfaceVariant, false, rw-28)
				ui.Box(c).Absolute().Left(rx + 14).Top(204).Width(rw - 28).Height(40).Children(func() {
					CenteredText(c, name, 0, 0, rw-28, 40, 22, s.Primary, true)
				})
				Label(c, "字体名称", rx+14, 246, 11, s.OnSurfaceVariant, false, rw-28)
				Label(c, "选择只会预览；点确认更换后才会应用到灵动岛。", rx, 300, 11, s.OnSurfaceVariant, false, rw)
				if p.selected != "" {
					Label(c, "确认后会立即重新排版展开卡片与胶囊。", rx, 320, 11, s.OnSurfaceVariant, false, rw)
				}

				// Actions: reset / cancel / confirm (font_picker.rs panel tail).
				Button(c, &a.Palette, "恢复默认", 28, dh-62, 150, 44, "恢复默认", "", true, true, func() {
					a.pushNative("IslandFontFamily", defaultIslandFont)
					a.pushToast("已恢复默认字体")
					open = false
				})
				Button(c, &a.Palette, "取消", dw-256, dh-62, 100, 44, "取消", "", true, true, func() {
					open = false
				})
				Button(c, &a.Palette, "确认更换", dw-142, dh-62, 114, 44, "确认更换", "", false,
					p.selected != "", func() {
						a.pushNative("IslandFontFamily", p.selected)
						a.pushToast(i18n.Tf("center.toast.island_font_switched", p.selected))
						open = false
					})
			}
		})
	})
	if !open {
		a.fontPicker = nil
	}
}
