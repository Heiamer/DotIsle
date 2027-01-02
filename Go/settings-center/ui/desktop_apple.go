package ui

import (
	"dotisle/settings/desktop"
	"dotisle/settings/themes"
	"fmt"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"math"
	"strings"
)

// appleWidgetsGallery 100% 全幅双栏小组件工作室：
// 左区（主画廊）：精简 16 款分类下划线 Tab + 紧凑搜索 + 2/3 列深空预览画廊 + 已摆放组件轨；
// 右区（316px 固定属性检查器，1px 竖线分割）：五档材质竖排精密列表 + 尺寸/透明度/光学设置 + 添加按钮。
func (a *App) appleWidgetsGallery(x, y, w float32) float32 {
	p, s := &a.Palette, &a.Palette.Scheme
	t := theme60(p)
	split := w >= 920 || a.widgetSplit60
	var leftW, rightX, rightW float32
	if split {
		if !a.widgetAsideShown {
			rightW = 316
		}
		leftW = w - rightW
		rightX = x + leftW
	} else {
		leftW = w
		rightX = x
		rightW = w
	}

	// 非双栏窄宽兼容单列模式（保障独立 widgetLibraryPanel/appleWidgetsGallery 窄宽度测试）
	if !split {
		y = a.widgetLibraryPanel(p, x+16, y+10, w-32) + 14
		y = a.widgetMaterialShowcase(p, x+16, y, w-32) + 14
		y = a.widgetGlassConfigPanel(p, x+16, y, w-32) + 14
		return a.appleWidgetsGridSection(p, s, &t, x+16, y, w-32)
	}

	if !enableWidgetStudioAI && a.widgetModeTab == 2 {
		a.widgetModeTab = 0
	}
	y = a.widgetTopModeBar(&t, x, y, w)
	if a.widgetModeTab == 1 {
		return a.widgetDeckPage(&t, x, y, w)
	}
	if enableWidgetStudioAI && a.widgetModeTab == 2 {
		return a.widgetStudioPage(&t, x, y, w)
	}

	// -------- 左区：顶部标题与水平下划线分类 Tab + 紧凑搜索框 + 深空精品组件网格 --------
	lx := x + 20
	lw := leftW - 40
	ly := y + 14

	heading60("桌面组件库", lx, ly+2, 18, t.text, 160)
	searchW := float32(212)
	searchX := lx + lw - searchW
	ui.Box().Style(style.Position(style.Absolute), style.Left(searchX), style.Top(ly), style.Width(searchW), style.Height(30), style.Radius(themes.RadiusControl60), style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)), style.Background(Col(t.inset))).IgnoreInput(true)
	icon60("search", searchX+9, ly+7, 15, t.muted).IgnoreInput(true)
	libState := a.widgetLibraryState()
	querySig := ui.NewSignal(libState.query)
	ui.Effect(func() {
		if v := querySig.Get(); v != libState.query {
			libState.query = v
			a.Refresh()
		}
	})
	ui.TextInputBase(querySig).
		Placeholder("搜索组件名称或键…").Style(style.Position(style.Absolute), style.Left(searchX+30), style.Top(ly+6), style.Width(searchW-38), style.Height(18), style.FixedLineHeight(18), style.Font(UIFont), style.FontSize(12), style.TextColor(Col(t.text)), style.Background(style.Transparent), style.BorderWidth(0), style.BorderColor(style.Transparent)).
		Label("搜索组件").FocusRing(false)

	ly += 38
	rule60(&t, x, ly+34, leftW)
	categories := []struct{ key, label string }{
		{"全部", fmt.Sprintf("全部 (%d)", len(widgetKindLabels))},
		{"效率与日程", "效率与日程"},
		{"音乐与桌搭", "音乐与桌搭"},
		{"硬件与性能", "硬件与性能"},
	}
	cx := lx
	for _, cat := range categories {
		cat := cat
		cw := max(float32(72), textWidth60(cat.label, 13)+24)
		tabItem60(&t, "wl-cat-"+cat.key, "wl-cat-"+cat.key, cat.label, cx, ly, cw, 34,
			a.widgetLibraryCategory() == cat.key, func() {
				a.setWidgetLibraryValue("_category", cat.key)
				a.cancelPendingWidgetPreviews()
			})
		cx += cw + 4
	}
	ly += 48
	leftEnd := a.appleWidgetsGridSection(p, s, &t, lx, ly, lw)

	if a.widgetAsideShown {
		return leftEnd
	}
	totalH := max(leftEnd, a.widgetInspector60(p, &t, rightX, y, rightW))
	ui.Box().Style(style.Position(style.Absolute), style.Left(rightX), style.Top(y), style.Width(1), style.Height(max(float32(clipH), totalH-y)), style.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
	return totalH
}

// widgetAsideW60 is the width of the pinned inspector, 0 when the page stacks.
func (a *App) widgetAsideW60(w float32) float32 {
	switch {
	case a.widgetModeTab != 0 || w < widgetSplitMin60:
		return 0
	case w < 920:
		return 280
	}
	return 316
}

const widgetSplitMin60 float32 = 760

// widgetAside60 scrolls on its own, so the options stay in reach however far
// down the gallery the chosen widget is.
func (a *App) widgetAside60(t *tokens60, x, w, h float32) {
	ui.ScrollView().Key("widget-inspector").Scrollbars(false).TrackScroll(a.namedScroll("widget-inspector")).Style(
		style.Position(style.Absolute), style.Left(x), style.Top(0), style.Width(w), style.Height(h),
	).Children(func() {
		ui.Box().Style(style.Width(w), style.Height(max(h, a.widgetInspectorH))).Children(func() {
			if end := a.widgetInspector60(&a.Palette, t, 0, 0, w); end != a.widgetInspectorH {
				a.widgetInspectorH = end
				a.requestAnimFrame()
			}
		})
	})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(0), style.Width(1), style.Height(h), style.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
}

// widgetInspector60 holds the options of the selected widget.
func (a *App) widgetInspector60(p *Palette, t *tokens60, rightX, y, rightW float32) float32 {
	rx := rightX + 18
	rw := rightW - 36
	ry := y + 16
	entries := a.widgetLibraryEntries()
	selectedKind, hasSelection := a.widgetLibrarySelectedKind(entries)
	selectedLabel := "未选择组件"
	if hasSelection {
		selectedLabel = "已选：" + widgetKindLabel(selectedKind)
	}
	heading60(selectedLabel, rx, ry, 14.5, t.text, rw)
	label60("在左侧点击任意组件预览即可选中", rx, ry+22, 12, t.muted, 400, rw)
	ry += 48
	Button60(t, "wl-add", rx, ry, rw, 32, "+ 添加到桌面", "", ButtonKindPrimary, a.widgetLibraryCanAdd(hasSelection), func() {
		kind, ok := a.widgetLibrarySelectedKind(a.widgetLibraryEntries())
		if !ok {
			return
		}
		a.pushToast("正在添加「" + widgetKindLabel(kind) + "」到桌面…")
		a.command("widgetAdd", a.widgetAddPayload(kind, resolvedWidgetSize(kind, a.widgetLibrarySize())))
	}).Key("wl-add").Label("添加到桌面")
	ry += 44
	rule60(t, rightX, ry, rightW)
	ry += 14

	// 小组件视觉主题一键切换（点屿原生 / macOS 主题）
	cfg := a.widgetGlassSettings()
	wtKey, _ := cfg["widgetTheme"].(string)
	wtIdx := 0
	if wtKey == "macos" {
		wtIdx = 1
	}
	heading60("小组件主题", rx, ry, 13, t.text, rw)
	ry += 24
	segmented60(t, []string{"点屿原生", "macOS 主题"}, rx, ry, rw, 30, wtIdx, func(i int) {
		wt := "default"
		if i == 1 {
			wt = "macos"
		}
		a.updateWidgetGlass(map[string]any{"widgetTheme": wt})
	})
	ry += 42
	rule60(t, rightX, ry, rightW)
	ry += 14

	// 五档光学材质 2 列紧凑网格（3 行共 114px，给检查器底部留足呼吸空白）
	heading60("材质", rx, ry, 13, t.text, rw)
	ry += 24
	matSwatches := map[string]uint32{
		"liquidGlass": 0x4A5568,
		"monetFrost":  0x636B88,
		"colorCard":   0x1E3A6E,
		"solidDark":   0x161619,
		"solidLight":  0xEDEDF0,
	}
	const matGap float32 = 8
	matW := (rw - matGap) / 2
	for i, mat := range widgetMaterials {
		mat := mat
		col, row := i%2, i/2
		mx := rx + float32(col)*(matW+matGap)
		my := ry + float32(row)*38
		mw := matW
		if i == len(widgetMaterials)-1 && len(widgetMaterials)%2 == 1 {
			mw = rw
		}
		on := a.widgetLibraryMaterial() == mat.key
		btn := ui.ButtonBase().Key("wl-showcase-"+mat.key).Style(
			style.Position(style.Absolute), style.Left(mx), style.Top(my), style.Width(mw), style.Height(32),
			style.Radius(themes.RadiusControl60), style.Cursor(style.CursorPointer),
			style.Background(Col(boolColor(on, t.inset, t.surface))),
			style.BorderWidth(1), style.BorderColor(Col(boolColor(on, t.blue, t.border))),
			style.Hover(style.Background(Col(t.inset))),
		).Label("切换材质 " + mat.label).AccessSelected(on)
		btn.OnClick(wrapClick(func() {
			a.setWidgetLibraryValue("_material", mat.key)
			a.cancelPendingWidgetPreviews()
		}))
		btn.Children(func() {
			ui.Box().Style(style.Position(style.Absolute), style.Left(8), style.Top(8), style.Width(16), style.Height(16), style.Radius(4), style.Background(Col(matSwatches[mat.key])), style.BorderWidth(1), style.BorderColor(AlphaCol(0xFFFFFF, 0.22))).IgnoreInput(true)
			label60(mat.label, 30, 7, 12, boolColor(on, t.text, t.secondary), boolWeight(on, 600, 400), mw-36).IgnoreInput(true)
		})
	}
	ry += float32((len(widgetMaterials)+1)/2)*38 + 4

	// 当材质为彩色动态卡时，提供按当前选中组件独立定制的 ColorPicker 取色板入口
	if a.widgetLibraryMaterial() == "colorCard" && hasSelection {
		customHex := a.widgetLibraryCardColor(selectedKind)
		defRGB := widgetDefaultCardColorRGB(selectedKind)
		curRGB := defRGB
		hexText := "自动语义色"
		if parsed, ok := parseHexColor(customHex); ok {
			curRGB = parsed
			hexText = strings.ToUpper(customHex)
		}
		label60("彩卡颜色 · "+widgetKindLabel(selectedKind), rx, ry+4, 12, t.secondary, 500, rw)
		ry += 24
		ui.Box().Style(
			style.Position(style.Absolute), style.Left(rx), style.Top(ry+3),
			style.Width(26), style.Height(26), style.Radius(7),
			style.Background(Col(curRGB)),
			style.BorderWidth(1), style.BorderColor(AlphaCol(t.text, 0.16)),
		).IgnoreInput(true)
		pickerKey := "wl-card-color-" + selectedKind
		targetKind := selectedKind
		pickW := rw - 34
		if customHex != "" {
			pickW = rw - 34 - 66
		}
		pickBtn := Button60(t, pickerKey, rx+34, ry, pickW, 32, hexText, "", ButtonKindSecondary, true, func() {
			a.openPickerCallback(pickerKey, widgetKindLabel(targetKind)+" · 彩卡颜色", curRGB, defRGB, func(hex string) {
				a.setWidgetLibraryCardColor(targetKind, hex)
			}, func() {
				a.setWidgetLibraryCardColor(targetKind, "")
			})
		})
		a.anchorPicker(pickBtn, pickerKey)
		if customHex != "" {
			Button60(t, "wl-card-color-reset", rx+rw-58, ry, 58, 32, "自动", "", ButtonKindSecondary, true, func() {
				a.setWidgetLibraryCardColor(targetKind, "")
			})
		}
		ry += 40
	}

	ry += 6
	rule60(t, rightX, ry, rightW)
	ry += 14

	// 组件尺寸 3 格紧凑选择
	heading60("组件尺寸", rx, ry, 13, t.text, rw)
	ry += 24
	count := widgetSizeOptions(selectedKind)
	szW := (rw - float32(count-1)*8) / float32(count)
	for i, sz := range widgetSizes[:count] {
		sz := sz
		selected := resolvedWidgetSize(selectedKind, a.widgetLibrarySize()) == sz.key
		bx := rx + float32(i)*(szW+8)
		btn := ui.ButtonBase().Key("wl-size-"+sz.key).Style(
			style.Position(style.Absolute), style.Left(bx), style.Top(ry), style.Width(szW), style.Height(34),
			style.Radius(themes.RadiusControl60), style.Cursor(style.CursorPointer),
			style.Background(Col(boolColor(selected, t.inset, t.surface))),
			style.BorderWidth(1), style.BorderColor(Col(boolColor(selected, t.blue, t.border))),
		).Label(sz.label + " " + widgetSizeGrid(sz.key)).AccessSelected(selected)
		btn.OnClick(wrapClick(func() {
			a.setWidgetLibraryValue("_defaultSize", sz.key)
			a.setWidgetLibraryValue("_sizeOverride", "1")
			a.cancelPendingWidgetPreviews()
		}))
		btn.Children(func() {
			centered60(sz.label+" "+widgetSizeGrid(sz.key), 0, 0, szW, 34, 12, boolColor(selected, t.text, t.secondary), boolWeight(selected, 600, 400)).IgnoreInput(true)
		})
	}
	ry += 46

	// 透明度精密细轨滑块
	opacity := a.widgetLibraryOpacity()
	heading60(fmt.Sprintf("透明度 %d%%", int(math.Round(opacity*100))), rx, ry, 13, t.text, rw)
	ry += 24
	Slider(p, "WidgetLibraryOpacity", rx, ry, rw-42, 24,
		widgetLibraryOpacityFraction(opacity), true, func(fraction float64) {
			a.setWidgetLibraryValue("_opacity", fmt.Sprintf("%.2f", widgetLibraryOpacityValue(fraction)))
			a.cancelPendingWidgetPreviews()
			a.Refresh()
		})
	rightLabel60(fmt.Sprintf("%d%%", int(math.Round(opacity*100))), rx+rw-38, ry+4, 38, 12, t.secondary, false)
	ry += 38

	rule60(t, rightX, ry, rightW)
	ry += 14

	// 光学玻璃、圆角与桌面网格精调摘要/展开
	mode, _ := cfg["backdropMode"].(string)
	isLive := mode == "live"
	heading60("背景与圆角", rx, ry, 13, t.text, rw-72)
	Button60(t, "wg-reset-side", rx+rw-68, ry-3, 68, 24, "恢复默认", "", 2, true, func() {
		a.updateWidgetGlass(map[string]any{
			"backdropMode": "wallpaper", "refraction": 0.65, "dispersion": 0.35,
			"blur": 0.55, "saturation": 1.35, "specularAngle": 135.0,
			"borderEnabled": true, "tintStrength": 0.32, "pauseOnOccluded": true,
			"liveCaptureFps": 30.0, "cornerPreset": "medium", "widgetTheme": "default",
			"marginLeft": 16.0, "marginTop": 16.0, "marginRight": 16.0, "marginBottom": 16.0,
		})
	})
	ry += 28
	modeIdx := 0
	if isLive {
		modeIdx = 1
	}
	segmented60(t, []string{"壁纸直读", "实时背后窗口"}, rx, ry, rw, 28, modeIdx, func(i int) {
		m := "wallpaper"
		if i == 1 {
			m = "live"
		}
		a.updateWidgetGlass(map[string]any{"backdropMode": m})
	})
	ry += 38
	cpKey, _ := cfg["cornerPreset"].(string)
	cpIdx := 1
	if cpKey == "small" {
		cpIdx = 0
	} else if cpKey == "large" {
		cpIdx = 2
	}
	segmented60(t, []string{"小圆角", "中圆角", "大圆角"}, rx, ry, rw, 28, cpIdx, func(i int) {
		a.updateWidgetGlass(map[string]any{"cornerPreset": []string{"small", "medium", "large"}[i]})
	})
	ry += 40
	return ry + 16
}

func boolWeight(cond bool, a, b int) int {
	if cond {
		return a
	}
	return b
}

func (a *App) appleWidgetsGridSection(p *Palette, s *themes.Scheme, t *tokens60, x, y, w float32) float32 {
	entries := a.widgetLibraryEntries()
	selectedKind, hasSelection := a.widgetLibrarySelectedKind(entries)
	cardCount := len(entries)
	for _, entry := range entries {
		if entry.kind == "clock" {
			cardCount++
		}
	}
	title := "选择组件 · " + itoa(len(entries)) + " 款精选"
	if hasSelection {
		title += " · 已选 " + widgetKindLabel(selectedKind)
	}
	heading60(title, x, y, 14, t.text, w)
	columns := 2
	if w >= 820 {
		columns = 3
	} else if w < 520 {
		columns = 1
	}
	const gap float32 = 14
	cw := desktop.Grid{Width: w, Gap: gap, Columns: uint32(columns)}.Resolve().Width
	cardH := float32(236)
	accent := t.blue
	stageColor := t.inset
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if len(entries) == 0 {
		// Empty search/category state: no card and no add target, never a hidden kind.
		Panel(p, x, y+30, w, 92, s.Container)
		Label("没有匹配的组件", x+24, y+50, 14, s.OnSurface, true, w-48)
		hint := "清空搜索或切换分类以继续选择；不会自动添加任何组件。"
		if q := strings.TrimSpace(a.widgetLibraryState().query); q != "" {
			if len(q) > 48 {
				q = q[:48] + "…"
			}
			hint = fmt.Sprintf("没有中文名称或 kind 键匹配「%s」；清空搜索或切换分类后重试，不会自动添加组件。", q)
		}
		Label(hint, x+24, y+75, 11, s.OnSurfaceVariant, false, w-48)
		y += 134
	} else {
		Label("标有「示例」的内容只用于预览。", x, y+26, 11, s.OnSurfaceVariant, false, w)
		y += 58
		type galleryCard struct {
			widgetLibraryEntry
			size string
		}
		cards := make([]galleryCard, 0, cardCount)
		overrideSize := a.widgetLibraryValue("_sizeOverride", "") == "1"
		chosenSize := a.widgetLibrarySize()
		for _, entry := range entries {
			sz := widgetKindDefaultSize(entry.kind)
			if overrideSize {
				sz = resolvedWidgetSize(entry.kind, chosenSize)
			}
			cards = append(cards, galleryCard{entry, sz})
		}
		if cardCount > len(entries) && !overrideSize {
			cards = append(cards, galleryCard{widgetLibraryEntry{"clock", "时钟"}, "medium"})
		}
		for i, entry := range cards {
			xx, yy := x+float32(i%columns)*(cw+gap), y+float32(i/columns)*(cardH+gap)
			// MyGo 1.0 保留模式由 ScrollView 原生做 GPU 视口裁剪；
			// 建树期不得读取响应式信号 a.scrollY()，否则每滚 1px 都会整树销毁重建并截断平滑滚轮惯性滑行。
			selected := hasSelection && entry.kind == selectedKind && resolvedWidgetSize(entry.kind, a.widgetSizeOf(entry.kind)) == entry.size
			cardBorder := AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)
			if p.HighContrast {
				cardBorder = Col(t.border)
			}
			ui.Box().Style(style.Position(style.Absolute), style.Left(xx), style.Top(yy), style.Width(cw), style.Height(cardH), style.Radius(themes.RadiusCard60), style.Background(Col(t.surface)), style.BorderWidth(1), style.BorderColor(cardBorder)).IgnoreInput(true)
			size := entry.size
			dims := widgetDims(size)
			scale := float32(1)
			if v := (cw - 40) / float32(dims[0]); v < scale {
				scale = v
			}
			if v := float32(150) / float32(dims[1]); v < scale {
				scale = v
			}
			stage := ui.ButtonBase().Key("select-"+entry.kind+":"+size).Style(style.Position(style.Absolute), style.Left(xx+10), style.Top(yy+10), style.Width(cw-20), style.Height(158), style.Radius(themes.RadiusInset60), style.Background(Col(stageColor)), style.Cursor(style.CursorPointer))
			if selected {
				stage.Style(style.BorderWidth(1.5), style.BorderColor(Col(accent)))
			} else if p.HighContrast {
				stage.Style(style.BorderWidth(1), style.BorderColor(Col(t.border)))
			} else {
				stage.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)))
			}
			stage.OnClick(wrapClick(func() {
				a.widgetLibraryState().selected = entry.kind
				a.setWidgetSize(entry.kind, size)
				a.setWidgetLibraryValue("_defaultSize", size)
			}))
			detail := fmt.Sprintf("%d × %d DIP", int(dims[0]), int(dims[1]))
			stage.Children(func() {
				if a.nativeWidgetPreview(entry.kind, size, (cw-20-float32(dims[0])*scale)/2, (158-float32(dims[1])*scale)/2, float32(dims[0])*scale, float32(dims[1])*scale) {
					detail += " · 示例"
				}
			})
			label60(entry.label, xx+12, yy+179, 13, t.text, 600, cw-124)
			label60(detail, xx+12, yy+201, 12, t.muted, 400, cw-124)
			Button60(t, "add-"+entry.kind+size+"Original",
				xx+cw-104, yy+184, 94, 30, "添加到桌面", "", ButtonKindPrimary, a.widgetLibraryCanAdd(true), func() {
					a.widgetLibraryState().selected = entry.kind
					a.setWidgetSize(entry.kind, size)
					a.pushToast("正在添加「" + entry.label + "」到桌面…")
					a.command("widgetAdd", a.widgetAddPayload(entry.kind, size))
				})
		}
		y += float32((len(cards)+columns-1)/columns)*(cardH+gap) + 12
	}
	if msg := stateString(a.State, "", "desktopWidgetError"); msg != "" {
		Label(msg, x, y, 12, s.Error, false, w)
		y += 32
	}
	heading60("已摆放组件 · "+itoa(a.widgetCount()), x, y, 15, t.text, w)
	y += 34
	return a.widgetRows(p, x, y, w)
}
