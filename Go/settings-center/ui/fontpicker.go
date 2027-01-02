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

// fontPickerView 渲染现代双栏字体选择器（左侧搜索与字体列表 + 右侧深色灵动岛胶囊实时预览）。
func (a *App) fontPickerView(w, h float32) {
	p := a.fontPicker
	if p.querySig == nil {
		p.querySig = ui.NewSignal(p.query)
	}
	if p.scroll == nil {
		p.scroll = ui.NewScrollState()
	}
	t := theme60(&a.Palette)
	dw := min(float32(760), max(float32(480), w-40))
	dh := min(float32(552), max(float32(380), h-40))
	open := true
	dismiss := func() {
		a.fontPicker = nil
		a.requestRebuild()
	}
	dialogBaseCompat(&open, dismiss, func(backdrop, panel ui.Element) {
		backdrop.Style(mygostyle.Background(AlphaCol(0, 0.40)))
		panel.Style(mygostyle.Width(dw), mygostyle.Height(dh)).Label("选择字体 · 灵动岛")
		modalSurface60(&panel, &t)
		panel.Children(func() {
			heading60("选择灵动岛字体", 24, 18, 17, t.text, dw-90)
			label60("搜索本机已安装的字体；选中后在右侧即时预览，确认后再应用到灵动岛。", 24, 42, 12, t.secondary, 400, dw-90)
			shellIconButton60(&t, "font-picker-close", "取消选择字体", "close", dw-48, 16, 32, dismiss)
			rule60(&t, 0, 68, dw)

			listW := min(float32(390), dw*0.52)
			// 现代圆角搜索框
			ui.Box().Style(
				mygostyle.Position(mygostyle.Absolute), mygostyle.Left(24), mygostyle.Top(82), mygostyle.Width(listW), mygostyle.Height(36),
				mygostyle.Radius(18), mygostyle.Background(Col(t.inset)), mygostyle.BorderWidth(1), hairline60(&t),
			).Children(func() {
				icon60("search", 12, 10, 16, t.muted).IgnoreInput(true)
			})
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
				Placeholder("搜索字体名称…").Style(
				mygostyle.Position(mygostyle.Absolute), mygostyle.Left(56), mygostyle.Top(84), mygostyle.Width(listW-44), mygostyle.Height(32),
				mygostyle.Font(UIFont), mygostyle.FontSize(13.5), mygostyle.TextColor(Col(t.text)),
				mygostyle.Background(mygostyle.Transparent), mygostyle.BorderWidth(0),
			).FocusRing(false).Label("搜索字体名称")

			// 字体列表
			listTop := float32(128)
			listH := dh - listTop - 72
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
			list := ui.ScrollView().Key("font-picker-list").TrackScroll(p.scroll).Style(
				mygostyle.Position(mygostyle.Absolute), mygostyle.Left(24), mygostyle.Top(listTop), mygostyle.Width(listW), mygostyle.Height(listH),
			)
			if a.Win != nil {
				attachSmoothWheel(&list, p.scroll, 2.2)
			}
			list.Children(func() {
				const rowStep float32 = 36
				ui.Box().Style(mygostyle.Width(listW-6), mygostyle.Height(max(listH, float32(len(rows))*rowStep+4))).Children(func() {
					for i, family := range rows {
						fam := family
						rowY := float32(i) * rowStep
						chosen := p.selected == fam
						row := ui.ButtonBase().Key("font-picker-row-"+fam).Style(
							mygostyle.Position(mygostyle.Absolute), mygostyle.Left(0), mygostyle.Top(rowY), mygostyle.Width(listW-10), mygostyle.Height(32),
							mygostyle.Radius(8), mygostyle.Cursor(mygostyle.CursorPointer),
						).Label("字体 " + fam)
						if chosen {
							row.Style(mygostyle.Background(activeFill60(&t)))
						} else {
							row.Style(mygostyle.Hover(mygostyle.Background(hoverFill60(&t))))
						}
						row.OnClick(func() {
							p.selected = fam
							a.requestRebuild()
						})
						row.Children(func() {
							if chosen {
								ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(0), mygostyle.Top(7), mygostyle.Width(3), mygostyle.Height(18), mygostyle.Radius(1.5), mygostyle.Background(Col(t.blue))).IgnoreInput(true)
							}
							label60(fam, 12, 6, 13.5, boolColor(chosen, t.blue, t.text), boolWeight(chosen, 600, 400), listW-46).IgnoreInput(true)
							if chosen {
								icon60("check", listW-34, 8, 15, t.blue).IgnoreInput(true)
							}
						})
					}
				})
			})
			if len(rows) == 0 {
				label60("没有匹配的字体", 36, listTop+12, 13, t.secondary, 400, listW-24)
			}

			// 右侧实时预览区（包含真实深色灵动岛胶囊模拟效果）
			family := a.fontPickerPreviewFamily()
			ensurePreviewFont(family)
			rx := 24 + listW + 20
			rw := dw - rx - 24
			label60("实时预览", rx, 84, 12.5, t.secondary, 600, rw)
			ui.Box().Style(
				mygostyle.Position(mygostyle.Absolute), mygostyle.Left(rx), mygostyle.Top(108), mygostyle.Width(rw), mygostyle.Height(210),
				mygostyle.Radius(14), mygostyle.Background(Col(t.inset)), mygostyle.BorderWidth(1), hairline60(&t),
			).Children(func() {
				// 灵动岛深色胶囊预览
				pillW := rw - 28
				ui.Box().Style(
					mygostyle.Position(mygostyle.Absolute), mygostyle.Left(14), mygostyle.Top(22), mygostyle.Width(pillW), mygostyle.Height(46),
					mygostyle.Radius(23), mygostyle.Background(Col(0x14171C)), mygostyle.BorderWidth(1), mygostyle.BorderColor(AlphaCol(0xFFFFFF, 0.14)),
					mygostyle.Justify(mygostyle.Center), mygostyle.Align(mygostyle.Center),
				).Children(func() {
					ui.Text(fontSample).Style(mygostyle.Font(family), mygostyle.FontSize(15), mygostyle.TextColor(Col(0xFFFFFF)), mygostyle.SingleLine(true))
				})
				// 大号明文排版展示
				ui.Box().Style(
					mygostyle.Position(mygostyle.Absolute), mygostyle.Left(14), mygostyle.Top(84), mygostyle.Width(pillW), mygostyle.Height(44),
					mygostyle.Radius(10), mygostyle.Background(Col(t.surface)), mygostyle.BorderWidth(1), hairline60(&t),
					mygostyle.Justify(mygostyle.Center), mygostyle.Align(mygostyle.Center),
				).Children(func() {
					ui.Text("01:24 · 25:00 · AaBbCc").Style(mygostyle.Font(family), mygostyle.FontSize(16), mygostyle.TextColor(Col(t.text)), mygostyle.SingleLine(true))
				})
				name := p.selected
				if name == "" {
					name = map[bool]string{true: p.current, false: "默认字体"}[p.current != defaultIslandFont]
				}
				label60("当前选中", 16, 144, 11.5, t.muted, 500, rw-32)
				heading60(name, 16, 164, 16, t.blue, rw-32)
			})
			label60("确认后会立即同步重新排版灵动岛胶囊与展开卡片。", rx, 332, 12, t.muted, 400, rw)

			// 底部操作栏
			rule60(&t, 0, dh-60, dw)
			Button60(&t, "恢复默认", 24, dh-46, 108, 34, "恢复默认", "", ButtonKindSecondary, true, func() {
				a.pushNative("IslandFontFamily", defaultIslandFont)
				a.pushToast("已恢复默认字体")
				a.fontPicker = nil
				a.requestRebuild()
			}).Label("恢复默认")
			Button60(&t, "取消", dw-220, dh-46, 84, 34, "取消", "", ButtonKindSecondary, true, dismiss).Label("取消")
			Button60(&t, "确认更换", dw-126, dh-46, 102, 34, "确认更换", "", ButtonKindPrimary, p.selected != "", func() {
				a.pushNative("IslandFontFamily", p.selected)
				a.pushToast("灵动岛字体已切换为 " + p.selected)
				a.fontPicker = nil
				a.requestRebuild()
			}).Label("确认更换")
		})
	})
}
