package ui

import (
	"cmp"
	"fmt"
	"math"
	"slices"
	"strings"
	"time"

	"dotisle/settings/desktop"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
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

// widgetPreviewMaterialPalette 返回组件库当前选定材质在精密舞台上的纯净中性玻璃与实色配色（零绿雾/零紫雾）。
func (a *App) widgetPreviewMaterialPalette(base *Palette) (style.Color, style.Color, themes.Scheme) {
	mat := a.widgetLibraryMaterial()
	scheme := base.Scheme
	switch mat {
	case "liquidGlass":
		if base.Dark {
			scheme.OnSurface = 0xEDEDF0
			scheme.OnSurfaceVariant = 0xB4B4BE
			scheme.High = 0x26262E
			scheme.Primary = 0xE5B869
			return AlphaCol(0x1E2028, 0.72), AlphaCol(0xFFFFFF, 0.24), scheme
		}
		scheme.OnSurface = 0x16161A
		scheme.OnSurfaceVariant = 0x52525E
		scheme.High = 0xE5E5EC
		scheme.Primary = 0x9A630E
		return AlphaCol(0xF8F8FA, 0.84), AlphaCol(0xFFFFFF, 0.78), scheme
	case "monetFrost":
		if base.Dark {
			scheme.OnSurface = 0xEDEDF0
			scheme.OnSurfaceVariant = 0xA8AAB8
			scheme.High = 0x24262E
			scheme.Primary = 0xA8B2E6
			return AlphaCol(0x1B1D24, 0.82), AlphaCol(0xFFFFFF, 0.16), scheme
		}
		scheme.OnSurface = 0x1A1B22
		scheme.OnSurfaceVariant = 0x555868
		scheme.High = 0xE6E7EE
		scheme.Primary = 0x4844B8
		return AlphaCol(0xF1F2F6, 0.88), AlphaCol(0xFFFFFF, 0.68), scheme
	case "colorCard":
		scheme.OnSurface = 0xFFFFFF
		scheme.OnSurfaceVariant = 0xD4E2F8
		scheme.High = 0x2A5298
		scheme.Primary = 0xE5B869
		return Col(0x1E3A6E), AlphaCol(0xFFFFFF, 0.18), scheme
	case "solidDark":
		scheme.OnSurface = 0xEDEDF0
		scheme.OnSurfaceVariant = 0x9A9AA6
		scheme.High = 0x26262C
		scheme.Primary = 0xE5B869
		return Col(0x161619), AlphaCol(0xFFFFFF, 0.08), scheme
	default: // solidLight
		scheme.OnSurface = 0x16161A
		scheme.OnSurfaceVariant = 0x646472
		scheme.High = 0xE8E8EE
		scheme.Primary = 0x8E5A08
		return Col(0xFFFFFF), AlphaCol(0x111114, 0.10), scheme
	}
}

func (a *App) appleDesktopPreview(p *Palette, kind, size string, x, y, w, h float32) {
	dims := widgetDims(size)
	pw, ph := float32(dims[0]), float32(dims[1])
	scale := w / pw
	bgCol, rimCol, matScheme := a.widgetPreviewMaterialPalette(p)
	savedPalette := a.Palette
	matPalette := *p
	matPalette.Scheme = matScheme
	matPalette.Dark = a.widgetLibraryMaterial() != "solidLight"
	a.Palette = matPalette
	defer func() { a.Palette = savedPalette }()

	// TODO(mygo 1.0): .Width(pw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Height(ph) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): transforms are attributes in 1.0 (s.X, s.Y, s.Scale, s.Rotate…, or s.Pose(s.Transform{…})), animated with ui.Animate(…); ui.Transforms([]s.Transform{…}) composes them in the order given, as the calls did
	// TODO(mygo 1.0): a transform's origin is an attribute in 1.0 (s.Origin(x, y), fractions of the box, its center when not set)
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(pw), style.Height(ph), style.Origin(0, 0), style.Scale(scale)).IgnoreInput(true).Children(func() {
		r := overviewRect{"", 8, 8, pw - 16, ph - 16}
		// TODO(mygo 1.0): .Left(r.x) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(r.y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(r.w) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Height(r.h) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(bgCol) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Border(rimCol) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(r.x), style.Top(r.y), style.Width(r.w), style.Height(r.h), style.Radius(24), style.Background(bgCol), style.BorderWidth(1.2), style.BorderColor(rimCol)).IgnoreInput(true)
		s := &matPalette.Scheme
		xx, yy, ww := float32(24), float32(24), pw-48
		small, large := size == "small", size == "large"
		if kind != "calendar" || small {
			Label(kindLabel(kind), xx, yy, 12, s.OnSurfaceVariant, true, ww)
		}
		src := a.overviewWidgetSource(kind)
		config, data := src.config, src.data
		value := func(text, detail string) {
			font := float32(46)
			if small {
				font = 36
			}
			Label(text, xx, yy+30, font, s.OnSurface, true, ww)
			Label(detail, xx, yy+95, 11, s.OnSurfaceVariant, false, ww)
		}
		switch kind {
		case "schedule":
			a.scheduleCard(config, xx, yy+30, ww, ph-yy-50, small)
		case "screenTime":
			a.screenTimeCard(xx, yy+30, ww, ph-yy-50, small)
		case "clock":
			now := time.Now()
			value(now.Format("15:04"), now.Format("1月2日")+" · "+[]string{"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"}[now.Weekday()])
		case "calendar":
			now := time.Now()
			if small {
				Label([]string{"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"}[now.Weekday()], xx, yy+28, 13, s.Primary, true, ww)
				Label(itoa(now.Day()), xx, yy+48, 58, s.OnSurface, false, ww)
			} else {
				ws := &widgetScheme{colors: p.Scheme}
				a.widgetCalendar(ws, xx, yy, ww, ph-48, large)
			}
		case "todos":
			today, _ := a.todoNow()
			items := []goTodo{}
			for _, t := range a.todoItems() {
				if !todoDone(t, today) {
					items = append(items, t)
				}
			}
			slices.SortStableFunc(items, func(a, b goTodo) int { return cmp.Compare(a.Date+a.Time, b.Date+b.Time) })
			rows := 2
			if small {
				rows = 1
			}
			if large {
				rows = 4
			}
			for i, t := range items {
				if i >= rows {
					break
				}
				if small {
					// TODO(mygo 1.0): .Background(Col(todoAccent(t, i))) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					ui.Box().Style(style.Position(style.Absolute), style.Left(xx), style.Top(yy+30), style.Width(4), style.Height(54), style.Radius(2), style.Background(Col(todoAccent(t, i)))).IgnoreInput(true)
					Label(t.Title, xx+12, yy+28, 15, s.OnSurface, true, ww-12)
					Label(todoTimeLabel(t, today), xx+12, yy+63, 11, s.OnSurfaceVariant, false, ww-12)
					continue
				}
				a.todoAgendaRow(t, i, xx-6, yy+27+float32(i)*55, ww+12, 49, i == 0, false)
			}
		case "focus":
			clock, detail, progress := "25:00", "准备开始", float64(0)
			if ts := a.timerItems(); len(ts) > 0 {
				clock, detail, progress = ts[0].clock(), ts[0].subtitle(), ts[0].progress()
			}
			ring := float32(64)
			if small {
				ring = 38
			}
			if large {
				ring = 156
			}
			cx, cy := pw-32-ring, yy+24
			if large {
				cx = (pw - ring) / 2
				cy = yy + 42
			} else if small {
				cx, cy = pw-24-ring, yy-6
			}
			widgetCircle(cx, cy, ring, progress, s.Primary, s.High)
			if large {
				CenteredText(clock, cx, cy+(ring-60)/2, ring, 60, 40, s.OnSurface, true)
				CenteredText(detail, xx, cy+ring+12, ww, 24, 11, s.OnSurfaceVariant, false)
			} else {
				font := float32(38)
				textW := ww - ring - 12
				if small {
					font, textW = 30, ww
				}
				clockY := yy + 23
				Label(clock, xx, clockY, font, s.OnSurface, true, textW)
				Label(detail, xx, clockY+LineHeight(font)+5, 10, s.OnSurfaceVariant, false, textW)
			}
			label, icon := "开始专注", "play_arrow"
			if ts := a.timerItems(); len(ts) > 0 && ts[0].Running {
				label, icon = "暂停专注", "pause"
			}
			wButton(&widgetScheme{colors: p.Scheme}, xx, ph-52, ww, 30, label, icon, false)
		case "music":
			cover := float32(60)
			if small {
				cover = 38
			}
			if large {
				cover = 100
			}
			// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			if bmp := a.coverBitmap(); bmp != nil {
				ui.Image(bmp).Fit(ui.Cover).Style(style.Position(style.Absolute), style.Left(xx), style.Top(yy+27), style.Width(cover), style.Height(cover), style.Radius(12))
			} else {
				// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(xx), style.Top(yy+27), style.Width(cover), style.Height(cover), style.Radius(12), style.Background(Col(s.High)))
				Icon("music_note", xx+cover/2-10, yy+27+cover/2-10, 20, s.OnSurfaceVariant)
			}
			tx, ty := xx+cover+12, yy+29
			if small {
				tx, ty = xx, yy+71
			}
			if large {
				tx, ty = xx, yy+143
			}
			title := a.trackTitle()
			if !a.hasTrack() {
				title = "还没有播放音乐"
			}
			Label(title, tx, ty, 12, s.OnSurface, true, pw-tx-24)
			if !small {
				Label(a.trackArtist(), tx, ty+26, 11, s.OnSurfaceVariant, false, pw-tx-24)
			}
			for i, icon := range []string{"skip_previous", "play_arrow", "skip_next"} {
				Icon(icon, pw/2-58+float32(i)*46, ph-43, 20, s.OnSurface)
			}
		case "system":
			m := a.widgetSystemMetrics()
			for i, row := range []struct {
				name string
				v    float64
				ok   bool
			}{{"CPU", m.cpu, m.hasCPU}, {"内存", m.memory, m.hasMemory}} {
				x, y, cw := xx+float32(i)*ww/2, yy+32, ww/2-10
				if small {
					x, y, cw = xx, yy+28+float32(i)*50, ww
				}
				Label(row.name, x, y, 11, s.OnSurfaceVariant, false, cw)
				text := "—"
				if row.ok {
					text = fmt.Sprintf("%.0f%%", row.v)
				}
				Label(text, x, y+19, 25, s.OnSurface, true, cw)
			}
		case "wireless":
			devices := a.wirelessBatteries()
			if len(devices) == 0 {
				Icon("headphones", xx, yy+34, 28, s.OnSurfaceVariant)
				Label("暂无连接的设备", xx, yy+78, 14, s.OnSurface, true, ww)
			}
			cols := 2
			if small {
				cols = 1
			}
			cw := ww / float32(cols)
			limit := cols
			if large {
				limit = 4
			}
			for i, d := range devices {
				if i >= limit {
					break
				}
				x, y := xx+float32(i%cols)*cw, yy+28+float32(i/cols)*137
				ring := float32(60)
				if small {
					ring = 50
				}
				fraction := float64(0)
				if d.known {
					fraction = d.percent / 100
				}
				widgetCircle(x+(cw-ring)/2, y, ring, fraction, s.Primary, s.High)
				icon := "headphones"
				if d.kind == "mouse" {
					icon = "mouse"
				}
				if d.kind == "keyboard" {
					icon = "keyboard"
				}
				if d.kind == "gamepad" {
					icon = "gamepad"
				}
				Icon(icon, x+(cw-24)/2, y+(ring-24)/2, 24, s.OnSurface)
				text := "—"
				if d.known {
					text = fmt.Sprintf("%.0f%%", d.percent)
				}
				CenteredText(text, x, y+ring+7, cw, 27, 20, s.OnSurface, true)
				CenteredText(d.name, x, y+ring+34, cw, 18, 10, s.OnSurfaceVariant, false)
			}
		case "note":
			// TODO(mygo 1.0): .Width(ww) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(xx), style.Top(yy+27), style.Width(ww), style.Height(3), style.Radius(1.5), style.Background(Col(0xE9BD51)))
			text := stateString(config, "", "text")
			if text == "" {
				break
			}
			for i, line := range strings.Split(text, "\n") {
				if i >= 3 && !large {
					break
				}
				Label(line, xx, yy+43+float32(i)*23, 14, s.OnSurface, false, ww)
			}
		case "anniversary":
			date, days, err := calendarDateDistance(stateString(config, "", "date"), time.Now())
			if err != nil {
				Label("设置重要日期", xx, yy+49, 16, s.OnSurface, true, ww)
			} else {
				if days < 0 {
					days = -days
				}
				value(itoa(days), "天 · "+date.Format("2006-01-02"))
			}
		case "weather":
			if t, ok := stateFloat(data, "temperature"); ok {
				value(fmt.Sprintf("%.0f°", t), stateString(data, "天气", "city"))
			} else {
				Icon("light_mode", xx, yy+32, 32, s.Primary)
				Label("等待天气数据", xx, yy+83, 14, s.OnSurface, true, ww)
			}
		case "battery":
			raw, _ := a.State["systemMetrics"].(map[string]any)
			if v, ok := stateFloat(raw, "batteryPercent"); ok {
				value(fmt.Sprintf("%.0f%%", v), "电池电量")
			} else {
				value("—", "未检测到电池")
			}
		case "storage":
			if free, ok := stateFloat(data, "free"); ok {
				value(fmt.Sprintf("%.0f", free/1e9), "GB 可用")
			} else {
				Label("暂无磁盘读数", xx, yy+57, 16, s.OnSurface, true, ww)
			}
		case "worldClock":
			value(stateString(data, "—", "clock"), stateString(data, "选择城市", "city"))
		case "launcher":
			// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(xx), style.Top(yy+33), style.Width(50), style.Height(50), style.Radius(25), style.Background(Col(s.High)))
			Icon("arrow_forward", xx+12, yy+45, 26, s.Primary)
			Label(stateString(config, "常用入口", "title"), xx, yy+95, 16, s.OnSurface, true, ww)
		case "today":
			for i, row := range []struct {
				n     int
				label string
			}{{a.pendingTodos(), "待办事项"}, {a.runningTimers(), "运行中计时"}} {
				x, y, cw := xx+float32(i)*ww/2, yy+30, ww/2
				if small {
					x, y, cw = xx, yy+26+float32(i)*48, ww
				}
				Label(itoa(row.n), x, y, 27, s.Primary, true, cw)
				Label(row.label, x, y+38, 10, s.OnSurfaceVariant, false, cw)
			}
		case "focusStats":
			root, _ := a.State["widgetData"].(map[string]any)
			stats, _ := root["focusStats"].(map[string]any)
			ms, _ := stateFloat(stats, "todayMs")
			value(itoa(int(ms/60000)), "今日专注 · 分钟")
		case "analogClock":
			now := time.Now()
			dial := float32(84)
			if small {
				dial = 76
			} else if large {
				dial = 156
			}
			dx, dy := xx+(ww-dial)/2, yy+26
			if !small && !large {
				dx, dy = xx+8, yy+24
			} else if large {
				dy = yy + 48
			}
			// TODO(mygo 1.0): .Left(dx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(dx), style.Top(dy), style.Width(dial), style.Height(dial), style.Radius(dial/2), style.Background(Col(s.High)))
			// TODO(mygo 1.0): .Left(dx + dial/2 - 2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(dy + dial*0.18) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(s.OnSurface)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(dx+dial/2-2), style.Top(dy+dial*0.18), style.Width(4), style.Height(dial*0.34), style.Radius(2), style.Background(Col(s.OnSurface)))
			// TODO(mygo 1.0): .Left(dx + dial/2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(dy + dial/2 - 1) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(dx+dial/2), style.Top(dy+dial/2-1), style.Width(dial*0.30), style.Height(3), style.Radius(1.5), style.Background(Col(0xFF9F0A)))
			// TODO(mygo 1.0): .Left(dx + dial/2 - 4) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(dy + dial/2 - 4) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(dx+dial/2-4), style.Top(dy+dial/2-4), style.Width(8), style.Height(8), style.Radius(4), style.Background(Col(0xFF9F0A)))
			if !small && !large {
				rx := dx + dial + 20
				rw := pw - 24 - rx
				Label([]string{"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"}[now.Weekday()], rx, yy+34, 13, 0xFF9F0A, true, rw)
				Label(now.Format("1月2日"), rx, yy+58, 24, s.OnSurface, true, rw)
				Label(now.Format("15:04:05"), rx, yy+94, 12, s.OnSurfaceVariant, false, rw)
			}
		case "activityRings":
			outer := float32(82)
			if large {
				outer = 140
			}
			rx := xx + (ww-outer)/2
			ry := yy + 28
			if !small && !large {
				rx = xx + 10
			}
			widgetCircle(rx, ry, outer, 0.72, 0xFA114F, s.High)
			widgetCircle(rx+11, ry+11, outer-22, 0.58, 0x30D158, s.High)
			widgetCircle(rx+22, ry+22, outer-44, 0.84, 0x32ADE6, s.High)
			if !small {
				lx, ly, lw := rx+outer+18, yy+32, pw-24-(rx+outer+18)
				if large {
					lx, ly, lw = xx, ry+outer+22, ww
				}
				for i, row := range []struct {
					lbl string
					col uint32
				}{{"专注  72%", 0xFA114F}, {"待办  58%", 0x30D158}, {"活跃  84%", 0x32ADE6}} {
					// TODO(mygo 1.0): .Left(lx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					// TODO(mygo 1.0): .Top(ly + float32(i)*30 + 5) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					// TODO(mygo 1.0): .Background(Col(row.col)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					ui.Box().Style(style.Position(style.Absolute), style.Left(lx), style.Top(ly+float32(i)*30+5), style.Width(8), style.Height(8), style.Radius(4), style.Background(Col(row.col)))
					Label(row.lbl, lx+14, ly+float32(i)*30, 12, s.OnSurface, true, lw-14)
				}
			}
		case "quickDock":
			tiles := []struct {
				label, icon string
				tint        uint32
			}{
				{"快速专注", "light_mode", 0xFF7B61},
				{"播放音乐", "play_arrow", 0x0A84FF},
				{"下一曲", "skip_next", 0x5E5CE6},
				{"待办清单", "arrow_forward", 0x30D158},
			}
			gap := float32(8)
			tw, th := (ww-gap)/2, (ph-yy-42-gap)/2
			for i, tile := range tiles {
				tx := xx + float32(i%2)*(tw+gap)
				ty := yy + 26 + float32(i/2)*(th+gap)
				// TODO(mygo 1.0): .Left(tx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Top(ty) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Width(tw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Height(th) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(tx), style.Top(ty), style.Width(tw), style.Height(th), style.Radius(14), style.Background(Col(s.High)))
				Icon(tile.icon, tx+12, ty+th/2-9, 18, tile.tint)
				if !small {
					Label(tile.label, tx+36, ty+th/2-8, 12, s.OnSurface, true, tw-42)
				}
			}
		case "quote":
			Label("“", xx+2, yy+22, 26, s.Primary, true, 24)
			quoteText := stateString(config, "少即是多，让桌面留出呼吸的秩序。", "text")
			Label(quoteText, xx+22, yy+34, 14, s.OnSurface, false, ww-26)
			Label("Apple Design · 点击切换", xx+2, ph-40, 10, s.OnSurfaceVariant, false, ww)
		case "photoFrame":
			// TODO(mygo 1.0): .Width(ww) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Height(ph - yy - 68) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(xx), style.Top(yy+26), style.Width(ww), style.Height(ph-yy-68), style.Radius(14), style.Background(Col(s.High)))
			Icon("light_mode", xx+ww/2-14, yy+(ph-yy-68)/2+4, 28, 0xF59E0B)
			CenteredText("拖入照片或目录", xx, yy+(ph-yy-68)/2+36, ww, 20, 11, s.OnSurface, true)
			Label(stateString(config, "桌面相框 · 点击切换", "caption"), xx+2, ph-36, 11, s.OnSurfaceVariant, false, ww)
		case "dropzone":
			// TODO(mygo 1.0): .Width(ww) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Height(ph - yy - 56) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(xx), style.Top(yy+26), style.Width(ww), style.Height(ph-yy-56), style.Radius(16), style.Background(Col(s.High)))
			Icon("arrow_forward", xx+ww/2-12, yy+(ph-yy-56)/2, 24, 0x06B6D4)
			CenteredText("拖放文件至此暂存", xx, yy+(ph-yy-56)/2+28, ww, 20, 12, s.OnSurface, true)
		case "systemPro":
			m := a.widgetSystemMetrics()
			cols := 3
			if small {
				cols = 2
			}
			cw := (ww - float32(cols-1)*6) / float32(cols)
			cards := []struct {
				name string
				val  string
			}{
				{"CPU", fmt.Sprintf("%.0f%%", m.cpu)},
				{"GPU", "24%"},
				{"RAM", fmt.Sprintf("%.0f%%", m.memory)},
			}
			for i := 0; i < cols; i++ {
				cx := xx + float32(i)*(cw+6)
				// TODO(mygo 1.0): .Left(cx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Width(cw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(cx), style.Top(yy+26), style.Width(cw), style.Height(52), style.Radius(12), style.Background(Col(s.High)))
				Label(cards[i].name, cx+8, yy+31, 9, s.OnSurfaceVariant, true, cw-16)
				Label(cards[i].val, cx+8, yy+46, 17, s.OnSurface, true, cw-16)
			}
			wMeter(xx, ph-56, ww, 6, float32(m.cpu/100), 0x10B981, s.High)
			Label("↓ 512 KB/s   ↑ 48 KB/s", xx+2, ph-40, 10, s.OnSurfaceVariant, true, ww)
		case "appFolder":
			type appTile struct {
				top, bot uint32
				glyph    string
			}
			tiles := []appTile{
				{0x38BDF8, 0x0284C7, "compass"},
				{0x374151, 0x111827, "terminal"},
				{0x34D399, 0x059669, "mail"},
				{0x64748B, 0x334155, "gear"},
				{0xFBBF24, 0xD97706, "note"},
				{0xF472B6, 0xDB2777, "music"},
				{0xA78BFA, 0x6D28D9, "wave"},
				{0x60A5FA, 0x2563EB, "clock"},
				{0x818CF8, 0x4F46E5, "calc"},
			}
			if large {
				gap := float32(12)
				cell := float32(74)
				ox, oy := xx+(ww-cell*3-gap*2)/2, yy+34
				for i := 0; i < 9; i++ {
					cx := ox + float32(i%3)*(cell+gap)
					cy := oy + float32(i/3)*(cell+gap)
					paintAppFolderTile(cx, cy, cell, 17, tiles[i].top, tiles[i].bot, tiles[i].glyph)
				}
			} else if small {
				// 小尺寸确保从 yy+26 起铺设 2×2 网格，与顶部“应用文件夹”标题保持充分间距绝不重叠。
				gap := float32(8)
				iconS := float32(46)
				ox := xx + (ww-iconS*2-gap)/2
				oy := yy + 26
				for i := 0; i < 4; i++ {
					cx := ox + float32(i%2)*(iconS+gap)
					cy := oy + float32(i/2)*(iconS+gap)
					paintAppFolderTile(cx, cy, iconS, 12, tiles[i].top, tiles[i].bot, tiles[i].glyph)
				}
			} else {
				gap := float32(10)
				iconS := float32(60)
				ox := xx + (ww-iconS*4-gap*3)/2
				cy := yy + 38
				for i := 0; i < 4; i++ {
					cx := ox + float32(i)*(iconS+gap)
					paintAppFolderTile(cx, cy, iconS, 15, tiles[i].top, tiles[i].bot, tiles[i].glyph)
				}
			}
		}
	})
}

// paintAppFolderTile 绘制 macOS/iOS 级立体渐变圆角磁贴与居中纯白矢量微图标。
func paintAppFolderTile(x, y, size, radius float32, topCol, botCol uint32, glyph string) {
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(size), style.Height(size), style.Radius(radius)).IgnoreInput(true).
		Draw(func(pc *ui.Painter, r ui.Rect) {
			pc.Clip(r, radius, func() {
				pc.FillGradient(r, ui.LinearGradient{From: Col(topCol), To: Col(botCol), Angle: 180}, 0)
				topHalf := ui.Rect{X: r.X, Y: r.Y, W: r.W, H: r.H * 0.45}
				pc.FillGradient(topHalf, ui.LinearGradient{From: AlphaCol(0xFFFFFF, 0.28), To: AlphaCol(0xFFFFFF, 0), Angle: 180}, 0)
			})
			pc.Border(r, AlphaCol(0xFFFFFF, 0.35), 0.8, radius)
			cx, cy := r.X+r.W/2, r.Y+r.H/2
			s := r.W * 0.46
			white := AlphaCol(0xFFFFFF, 0.96)
			sw := max(1.5, s*0.11)
			fillCircle := func(x, y, rad float32, c style.Color) {
				var cp ui.Path
				cp.Circle(x, y, rad)
				pc.FillPath(&cp, c)
			}
			strokeCircle := func(x, y, rad, width float32, c style.Color) {
				var cp ui.Path
				cp.Circle(x, y, rad)
				pc.StrokePath(&cp, width, c)
			}
			switch glyph {
			case "compass":
				strokeCircle(cx, cy, s*0.44, sw, white)
				var needle ui.Path
				needle.MoveTo(cx+s*0.24, cy-s*0.24)
				needle.LineTo(cx+s*0.07, cy+s*0.07)
				needle.LineTo(cx-s*0.24, cy+s*0.24)
				needle.LineTo(cx-s*0.07, cy-s*0.07)
				needle.Close()
				pc.FillPath(&needle, white)
			case "terminal":
				var p ui.Path
				p.MoveTo(cx-s*0.36, cy-s*0.24)
				p.LineTo(cx-s*0.06, cy)
				p.LineTo(cx-s*0.36, cy+s*0.24)
				p.MoveTo(cx+s*0.04, cy+s*0.24)
				p.LineTo(cx+s*0.38, cy+s*0.24)
				pc.StrokePath(&p, sw, white)
			case "mail":
				bw, bh := s*0.86, s*0.64
				pc.Border(ui.Rect{X: cx - bw/2, Y: cy - bh/2, W: bw, H: bh}, white, sw, s*0.1)
				var p ui.Path
				p.MoveTo(cx-bw/2+1, cy-bh/2+1)
				p.LineTo(cx, cy+bh*0.12)
				p.LineTo(cx+bw/2-1, cy-bh/2+1)
				pc.StrokePath(&p, sw, white)
			case "gear":
				strokeCircle(cx, cy, s*0.26, sw, white)
				for k := 0; k < 6; k++ {
					ang := float64(k) * math.Pi / 3
					pc.Line(cx+float32(math.Cos(ang))*s*0.30, cy+float32(math.Sin(ang))*s*0.30,
						cx+float32(math.Cos(ang))*s*0.44, cy+float32(math.Sin(ang))*s*0.44, sw, white)
				}
			case "note":
				pc.Fill(ui.Rect{X: cx - s*0.36, Y: cy - s*0.42, W: s * 0.72, H: s * 0.84}, white, s*0.1)
				lineC := AlphaCol(botCol, 0.75)
				for _, dy := range []float32{-0.16, 0.04, 0.24} {
					pc.Line(cx-s*0.18, cy+s*dy, cx+s*0.18, cy+s*dy, 1.4, lineC)
				}
			case "music":
				fillCircle(cx-s*0.20, cy+s*0.24, s*0.15, white)
				fillCircle(cx+s*0.20, cy+s*0.16, s*0.15, white)
				var st ui.Path
				st.MoveTo(cx-s*0.09, cy+s*0.22)
				st.LineTo(cx-s*0.09, cy-s*0.28)
				st.LineTo(cx+s*0.31, cy-s*0.36)
				st.LineTo(cx+s*0.31, cy+s*0.14)
				pc.StrokePath(&st, sw, white)
			case "wave":
				var wv ui.Path
				wv.MoveTo(cx-s*0.42, cy+s*0.05)
				wv.LineTo(cx-s*0.16, cy+s*0.05)
				wv.LineTo(cx-s*0.03, cy-s*0.28)
				wv.LineTo(cx+s*0.12, cy+s*0.26)
				wv.LineTo(cx+s*0.24, cy)
				wv.LineTo(cx+s*0.42, cy)
				pc.StrokePath(&wv, sw, white)
			case "clock":
				strokeCircle(cx, cy, s*0.42, sw, white)
				pc.Line(cx, cy, cx, cy-s*0.24, sw, white)
				pc.Line(cx, cy, cx+s*0.20, cy+s*0.10, sw, Col(0xFFE082))
			default:
				for row := 0; row < 2; row++ {
					for col := 0; col < 2; col++ {
						kx := cx - s*0.18 + float32(col)*s*0.36
						ky := cy - s*0.18 + float32(row)*s*0.36
						colDot := white
						if row == 1 && col == 1 {
							colDot = Col(0xFF9F0A)
						}
						fillCircle(kx, ky, s*0.12, colDot)
					}
				}
			}
		})
}
