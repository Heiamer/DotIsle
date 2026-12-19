// The widgets page: library catalog, search/category filters, size/material/opacity
// controls, and the list of placed desktop widgets. Gallery card previews render
// through nativeWidgetPreview.
package ui

import (
	"fmt"
	"math"
	"strings"
	"time"

	"dotisle/settings/desktop"
	"dotisle/settings/i18n"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

// widgetLibraryEntry is one searchable library kind. Labels are Chinese display
// names; kind is the serde camelCase value used in the widgetAdd payload.
type widgetLibraryEntry struct{ kind, label string }

const (
	widgetTabActive  = 0 // 已摆放组件
	widgetTabGallery = 1 // 组件库
)

// widgetLibraryState holds page-local search, tab, and selection state. It lives outside
// App.State because TextInput needs a stable string pointer across state packets.
type widgetLibraryState struct {
	query     string
	selected  string
	previews  map[widgetPreviewKey]widgetPreviewResult
	pending   bool
	tab       int
	tabChosen bool
}

func (a *App) widgetLibraryState() *widgetLibraryState {
	if a.widgetLibrary == nil {
		a.widgetLibrary = &widgetLibraryState{}
	}
	return a.widgetLibrary
}

// widgetLibraryTab resolves the active Desktop Widgets tab. On first visit it
// defaults to Active when at least one widget is placed, or Gallery when empty.
func (a *App) widgetLibraryTab() int {
	state := a.widgetLibraryState()
	if !state.tabChosen {
		if a.widgetCount() > 0 {
			state.tab = widgetTabActive
		} else {
			state.tab = widgetTabGallery
		}
		state.tabChosen = true
	}
	return state.tab
}

func (a *App) setWidgetLibraryTab(tab int) {
	if tab != widgetTabActive && tab != widgetTabGallery {
		tab = widgetTabGallery
	}
	state := a.widgetLibraryState()
	state.tab = tab
	state.tabChosen = true
}

// widgetKindLabel returns the localized display name for a kind key.
func widgetKindLabel(kind string) string {
	key := "widgets.kind." + kind
	if v := i18n.T(key); v != key && v != "" {
		return v
	}
	for _, entry := range widgetKindLabels {
		if entry.kind == kind {
			return i18n.Tr(entry.label)
		}
	}
	return kind
}

// Kind 值为 serde camelCase（desktop_widgets.rs rename_all = "camelCase"）。
var widgetKindLabels = []widgetLibraryEntry{
	{"clock", "时钟"}, {"calendar", "日历"}, {"todos", "待办"}, {"focus", "专注计时"},
	{"music", "音乐"}, {"system", "系统状态"}, {"note", "便签"}, {"anniversary", "纪念日倒数"},
	{"weather", "天气"}, {"today", "今日概览"}, {"battery", "电量"}, {"storage", "存储空间"},
	{"worldClock", "世界时钟"}, {"launcher", "快捷启动"}, {"focusStats", "专注统计"}, {"wireless", "无线设备电量"}, {"schedule", "日程倒计时"}, {"screenTime", "用机时长"},
	{"analogClock", "模拟表盘"}, {"activityRings", "效率三环"}, {"quickDock", "控制矩阵"}, {"quote", "杂志日签"},
	{"photoFrame", "桌面相框"}, {"dropzone", "文件暂存台"}, {"systemPro", "性能探针 Pro"}, {"appFolder", "应用文件夹"},
	{"aiQuota", "AI 额度监控"}, {"netSpeed", "实时网速"}, {"yearProgress", "年度进度"},
	{"pomodoro", "极简番茄钟"}, {"habitTracker", "每日习惯打卡"}, {"volumeSlider", "音量与亮度"},
	{"countdown", "事件倒计时"}, {"uptime", "系统运行时长"}, {"waterGoal", "饮水打卡"}, {"shortcuts", "系统快捷"},
	{"cpuTemp", "硬件温度"}, {"diskSpeed", "磁盘读写"}, {"clipboard", "剪贴板速览"}, {"whiteNoise", "白噪音氛围"},
	{"daylight", "昼夜日照"}, {"miniCalendar", "极简周历"},
}

// 桌面小组件只提供两档不透明材质，键名与 allegro::theme::WidgetMaterial 的 as_str 完全一致。
// Lumen / Acrylic 枚举值与旧持久化键仍然识别，但不再出现在任何菜单/选项里。
var widgetMaterials = []struct {
	key, label, en string
}{
	{"solidDark", "纯黑曜石", "Solid Dark"},
	{"solidLight", "纯白极简", "Solid Light"},
}

// normalizeWidgetMaterial 把持久化材质键收敛到对外提供的两档。
// 显式 solidDark / solidLight 照写；lumen / acrylic 及任何未知键按系统深浅色回落，不报错。
func normalizeWidgetMaterial(key string, dark bool) string {
	switch key {
	case "solidDark", "solidLight":
		return key
	}
	if dark {
		return "solidDark"
	}
	return "solidLight"
}

func widgetMaterialLabel(key string) string {
	for _, m := range widgetMaterials {
		if m.key == key {
			if i18n.IsEnglish() {
				return m.en
			}
			return m.label
		}
	}
	if i18n.IsEnglish() {
		return "Solid Dark"
	}
	return "纯黑曜石"
}

// widgetLibraryValue 读取小组件库的临时选择（存放在仅由组件页使用的 widgetSizes 映射中）。
func (a *App) widgetLibraryValue(key, fallback string) string {
	if a.widgetSizes != nil {
		if v := a.widgetSizes[key]; v != "" {
			return v
		}
	}
	return fallback
}

func (a *App) setWidgetLibraryValue(key, value string) {
	if a.widgetSizes == nil {
		a.widgetSizes = map[string]string{}
	}
	a.widgetSizes[key] = value
}

func (a *App) widgetLibraryMaterial() string {
	return normalizeWidgetMaterial(a.widgetLibraryValue("_material", ""), a.Prefs.Dark)
}

func (a *App) widgetLibraryOpacity() float64 {
	raw := a.widgetLibraryValue("_opacity", "1.00")
	var value float64
	if _, err := fmt.Sscanf(raw, "%f", &value); err != nil {
		value = 1.0
	}
	if value < 0.05 {
		value = 0.05
	}
	if value > 1 {
		value = 1
	}
	return value
}

// widgetLibrarySearchWidth keeps the search field inside the panel's 24 DIP
// right inset: it is anchored at the right edge and shrinks before overflowing.
func widgetLibrarySearchWidth(w float32) float32 {
	width := float32(244)
	if limit := w - 48 - 168; width > limit {
		width = limit
	}
	if width < 140 {
		width = 140
	}
	return width
}

// widgetLibraryCategoryScale shrinks the four fixed-width filter chips only
// when the content column is too narrow for their reference widths and gaps.
func widgetLibraryCategoryScale(w float32) float32 {
	const base = 108 + 126*3
	avail := w - 48 - 24
	if avail >= base {
		return 1
	}
	if avail <= 0 {
		return 0
	}
	return avail / base
}

// widgetLibraryOpacityFraction maps the 5..100% committed value to the Slider's
// 0..1 thumb fraction. widgetLibraryOpacityValue is its exact inverse, so the
// thumb does not jump when the committed value is read back on the next frame.
func widgetLibraryOpacityFraction(value float64) float64 {
	return clamp01((value - 0.05) / 0.95)
}

func widgetLibraryOpacityValue(fraction float64) float64 {
	return 0.05 + clamp01(fraction)*0.95
}

// widgetCategoryOf 将所有桌面组件归入小组件库的三个分类。
func widgetCategoryOf(kind string) string {
	switch kind {
	case "calendar", "todos", "focus", "today", "schedule", "anniversary", "focusStats", "screenTime", "clock", "worldClock", "weather", "yearProgress", "pomodoro", "habitTracker", "countdown", "waterGoal", "clipboard", "miniCalendar":
		return "效率与日程"
	case "music", "quote", "photoFrame", "analogClock", "appFolder", "launcher", "note", "plugin", "volumeSlider", "whiteNoise", "daylight":
		return "音乐与桌搭"
	case "system", "battery", "storage", "wireless", "systemPro", "dropzone", "quickDock", "activityRings", "aiQuota", "netSpeed", "cpuTemp", "diskSpeed", "uptime", "shortcuts":
		return "硬件与性能"
	}
	return "全部"
}

// widgetCategoryCount returns the live count of widget kinds in the given category.
func widgetCategoryCount(category string) int {
	if category == "全部" {
		return len(widgetKindLabels)
	}
	n := 0
	for _, entry := range widgetKindLabels {
		if widgetCategoryOf(entry.kind) == category {
			n++
		}
	}
	return n
}

func (a *App) widgetLibraryCategory() string { return a.widgetLibraryValue("_category", "全部") }

// widgetLibraryMatches matches the Chinese display name and the serde kind key
// (case-insensitive), trimmed; an empty query matches everything.
func widgetLibraryMatches(entry widgetLibraryEntry, query string) bool {
	q := strings.ToLower(strings.TrimSpace(query))
	if q == "" {
		return true
	}
	return strings.Contains(strings.ToLower(entry.label), q) ||
		strings.Contains(strings.ToLower(entry.kind), q)
}

// widgetLibraryEntries returns the visible entries for the current category and
// search query, in the deterministic catalog order.
func (a *App) widgetLibraryEntries() []widgetLibraryEntry {
	category := a.widgetLibraryCategory()
	query := a.widgetLibraryState().query
	out := make([]widgetLibraryEntry, 0, len(widgetKindLabels))
	for _, entry := range widgetKindLabels {
		if category != "全部" && widgetCategoryOf(entry.kind) != category {
			continue
		}
		if widgetLibraryMatches(entry, query) {
			out = append(out, entry)
		}
	}
	return out
}

// widgetLibrarySelectedKind resolves the explicit selection against the visible
// entries. A hidden selection is never returned; it is reset to the first visible
// entry, and an empty result clears it so Add cannot add a hidden kind.
func (a *App) widgetLibrarySelectedKind(entries []widgetLibraryEntry) (string, bool) {
	state := a.widgetLibraryState()
	for _, entry := range entries {
		if entry.kind == state.selected {
			return entry.kind, true
		}
	}
	if len(entries) == 0 {
		state.selected = ""
		return "", false
	}
	state.selected = entries[0].kind
	return state.selected, true
}

func (a *App) setWidgetLibrarySelection(kind string) {
	a.widgetLibraryState().selected = kind
}

// widgetLibraryCanAdd gates the production add button on connection, capacity
// (16 placed widgets), and a resolved visible selection.
func (a *App) widgetLibraryCanAdd(hasSelection bool) bool {
	return a.widgetEditor == nil && a.Connected && a.widgetCount() < 16 && hasSelection
}

var widgetSizes = []struct {
	key      string
	label    string
	wPx, hPx float64
}{
	{"small", "小", 164, 164},
	{"medium", "大", 340, 164},
	{"large", "特大", 340, 340},
}

func widgetSizeOptions(kind string) int {
	switch kind {
	case "clock", "calendar", "weather", "music", "system", "systemPro", "todos", "note", "worldClock", "aiQuota", "photoFrame", "appFolder", "plugin":
		return len(widgetSizes)
	}
	return 2
}

func resolvedWidgetSize(kind, size string) string {
	if size == "large" || size == "Large" || size == "4x4" {
		return widgetSizes[widgetSizeOptions(kind)-1].key
	}
	return size
}

func widgetKindDefaultSize(kind string) string {
	switch kind {
	case "clock", "calendar", "photoFrame", "analogClock", "activityRings", "appFolder", "volumeSlider":
		return "small"
	}
	return "medium"
}

// widgetSizeOf reads the per-kind size choice (model.widget_sizes); without an
// explicit choice it follows the Rust per-kind default rather than always 2×1.
func (a *App) widgetSizeOf(kind string) string {
	if size := a.widgetSizes[kind]; size != "" {
		return size
	}
	if v, ok := a.State["desktopWidgetSizes"].(map[string]any); ok {
		if s, ok := v[kind].(string); ok {
			return s
		}
	}
	return widgetKindDefaultSize(kind)
}

// widgetLibrarySize 是小组件库面板的默认尺寸选择（A4：小 1×1 / 大 2×1 / 特大 2×2）。
func (a *App) widgetLibrarySize() string { return a.widgetLibraryValue("_defaultSize", "medium") }

// widgetsPage mirrors desktop_cards.rs gallery at the same section rhythm.
func (a *App) widgetsPage(c *ui.Context, x, y, w float32) float32 {
	return a.appleWidgetsGallery(c, x, y, w)
}

// setWidgetSize persists the per-kind size choice through the island (WidgetSize).
func (a *App) setWidgetSize(kind, size string) {
	if a.widgetSizes == nil {
		a.widgetSizes = map[string]string{}
	}
	a.widgetSizes[kind] = size
}

func widgetDims(size string) [2]float64 {
	switch size {
	case "small":
		return [2]float64{164, 164}
	case "large":
		return [2]float64{340, 340}
	}
	return [2]float64{340, 164}
}

// widgetSizeGrid 是尺寸规格卡上的 apple-widget-craft 半格跨度标签（CELL=76, GAP=12, R=38）。
func widgetSizeGrid(size string) string {
	switch size {
	case "small":
		return "2×2"
	case "large":
		return "4×4"
	}
	return "4×2"
}

// widgetLibraryPanel renders the compact 136px gallery toolbar:
// Row 1: dynamic category chips + search input.
// Row 2: compact size pills + single inline material toggle + opacity slider.
func (a *App) widgetLibraryPanel(c *ui.Context, p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	const panelH float32 = 136
	const pad float32 = 24
	card60(c, &t, x, y, w, panelH, themes.RadiusCard60)

	innerW := max(float32(0), w-pad*2)

	// Row 1: dynamic category chips on the left, search field anchored on the right.
	categories := []struct {
		key, label string
	}{
		{"全部", fmt.Sprintf("全部 (%d)", widgetCategoryCount("全部"))},
		{"效率与日程", fmt.Sprintf("效率与日程 (%d)", widgetCategoryCount("效率与日程"))},
		{"音乐与桌搭", fmt.Sprintf("音乐与桌搭 (%d)", widgetCategoryCount("音乐与桌搭"))},
		{"硬件与性能", fmt.Sprintf("硬件与性能 (%d)", widgetCategoryCount("硬件与性能"))},
	}
	searchW := widgetLibrarySearchWidth(w)
	const chipBase float32 = 98 + 136*3
	const chipGaps float32 = 8 * 3
	const row1Gap float32 = 12
	if innerW < chipBase+chipGaps+row1Gap+searchW {
		if capW := innerW * 0.28; capW < searchW {
			searchW = max(float32(140), capW)
		}
	}
	catW := min(chipBase+chipGaps, max(float32(0), innerW-searchW-row1Gap))
	catLabels := make([]string, len(categories))
	catSelected := 0
	currentCat := a.widgetLibraryCategory()
	for i, cat := range categories {
		catLabels[i] = cat.label
		if currentCat == cat.key {
			catSelected = i
		}
	}
	segmented60(c, &t, catLabels, x+pad, y+17, catW, 32, catSelected, func(i int) {
		a.setWidgetLibraryValue("_category", categories[i].key)
	})

	colGap := float32(26)
	leftW := desktop.Grid{Width: w, Left: 24, Right: 24, Gap: colGap, Columns: 2}.Resolve().Width
	rightX := x + 24 + leftW + colGap
	rightW := w - 24 - (rightX - x)

	Label(c, "组件尺寸", x+24, y+106, 12, s.OnSurface, true, leftW)
	count := widgetSizeOptions(selectedKind)
	cardW := desktop.Grid{Width: leftW, Gap: 10, Columns: uint32(count)}.Resolve().Width
	for i, sz := range widgetSizes[:count] {
		sz := sz
		bx := x + 24 + float32(i)*(cardW+10)
		by := y + 128
		selected := resolvedWidgetSize(selectedKind, a.widgetLibrarySize()) == sz.key
		card := ui.ButtonBase(c).Key("wl-size-" + sz.key).Absolute().Left(bx).Top(by).Width(cardW).Height(80).
			Radius(12).Background(Col(s.High)).Label(sz.label + " " + widgetSizeGrid(sz.key)).Cursor(ui.CursorPointer)
		if selected {
			card.Border(1.5, Col(s.Primary))
		} else {
			card.Border(1, AlphaCol(s.OnSurface, 0.07))
		}
	}
	sizeTotalW := sizeWidths[0] + sizeWidths[1] + sizeWidths[2] + sizeGap*2
	segmented60(c, &t, sizeLabels, rx, y+82, sizeTotalW, 32, sizeSel, func(i int) {
		a.setWidgetLibraryValue("_defaultSize", widgetSizes[i].key)
		a.setWidgetLibraryValue("_sizeOverride", "1")
	})
	rx += sizeTotalW

	matGap := float32(16)
	matW := float32(196)
	if narrow {
		matGap = 8
		matW = 160
	}
	rx += matGap
	matLabels := make([]string, len(widgetMaterials))
	matIdx := 0
	curMat := a.widgetLibraryMaterial()
	for i, mat := range widgetMaterials {
		matLabels[i] = mat.label
		if mat.key == curMat {
			matIdx = i
		}
	}
	segmented60(c, &t, matLabels, rx, y+82, matW, 32, matIdx, func(idx int) {
		if idx >= 0 && idx < len(widgetMaterials) {
			a.setWidgetLibraryValue("_material", widgetMaterials[idx].key)
		}
	})
	rx += matW + matGap

	opacity := a.widgetLibraryOpacity()
	opacityText := fmt.Sprintf("透明度 %d%%", int(math.Round(opacity*100)))
	labelW := float32(82)
	if narrow {
		labelW = 72
	}
	availOpacity := (x + w - pad) - rx
	sliderW := min(float32(180), max(float32(64), availOpacity-labelW-8))
	sliderX := x + w - pad - sliderW
	labelX := sliderX - labelW - 8
	if labelX < rx {
		labelX = rx
		sliderX = labelX + labelW + 6
		sliderW = max(float32(56), (x+w-pad)-sliderX)
	}
	label60(c, opacityText, labelX, y+90, 12, t.secondary, 600, labelW)
	// The Slider works in 0..1 fractions; the committed 5..100% value and this
	// callback are exact inverse mappings so the thumb does not move next frame.
	slider60(c, &t, "WidgetLibraryOpacity", sliderX, y+85, sliderW, 26,
		widgetLibraryOpacityFraction(opacity), 0, 1, func(fraction float64) {
			a.setWidgetLibraryValue("_opacity", fmt.Sprintf("%.2f", widgetLibraryOpacityValue(fraction)))
		})

	Label(c, "拖动松开后自动对齐，右键可整理当前屏幕", x+24, y+panelH-36, 11, s.OnSurfaceVariant, false, w-260)
	if w >= 560 {
		Label(c, selectedLabel, x+w-24-132-12-160, y+panelH-68, 10.5, s.OnSurfaceVariant, false, 160)
	}
	Button(c, p, "wl-add", x+w-24-132, y+panelH-52, 132, 34, "+ 添加到桌面", "", false,
		a.widgetLibraryCanAdd(hasSelection), func() {
			kind, ok := a.widgetLibrarySelectedKind(a.widgetLibraryEntries())
			if !ok {
				return
			}
			a.command("widgetAdd", map[string]any{
				"kind": kind, "size": resolvedWidgetSize(kind, a.widgetLibrarySize()), "style": "original",
				"scale": 1.25, "material": a.widgetLibraryMaterial(), "opacity": a.widgetLibraryOpacity(),
			})
		})
	return y + panelH
}

// boolColor returns a when flag is true, otherwise b.
func boolColor(flag bool, a, b uint32) uint32 {
	if flag {
		return a
	}
	return b
}

func (a *App) widgetMaterialShowcase(c *ui.Context, p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	Label(c, "两档材质对比", x, y, 14, s.OnSurface, true, w)
	Label(c, "选择深浅底色，组件会根据内容调整色调。", x, y+24, 11, s.OnSurfaceVariant, false, w)
	top := y + 44
	stageH := float32(122)
	pad := float32(0)
	cardW := desktop.Grid{Width: w, Left: pad, Right: pad, Gap: 12, Columns: 2}.Resolve().Width
	cardTop := top + 10
	cardH := float32(102)
	type swatch struct {
		mat      string
		bg, line ui.Color
		ink, sub uint32
	}
	swatches := []swatch{
		{"solidDark", Col(0x1E1F20), AlphaCol(0xFFFFFF, 0.10), 0xDDDDDE, 0x9A9A9B},
		{"solidLight", Col(0xFFFFFF), AlphaCol(0, 0.10), 0x262626, 0x7F7F7F},
	}
	for i, sw := range swatches {
		sw := sw
		bx := x + pad + float32(i)*(cardW+12)
		on := a.widgetLibraryMaterial() == sw.mat
		btn := ui.ButtonBase(c).Key("wl-showcase-" + sw.mat).Absolute().Left(bx).Top(cardTop).Width(cardW).Height(cardH).
			Radius(15).Background(sw.bg).Cursor(ui.CursorPointer).Label("切换材质 " + widgetMaterialLabel(sw.mat))
		if on {
			btn.Border(2, Col(0x0088FF))
		} else {
			btn.Border(1, sw.line)
		}
		if btn.Clicked() {
			a.setWidgetLibraryValue("_material", sw.mat)
		}
		btn.Children(func() {
			labelX := float32(16)
			if cardW >= 224 && a.Win != nil {
				a.widgetPreviewWithMaterial(c, "clock", "small", sw.mat, 8, 8, 86, 86)
				labelX = 106
			}
			Label(c, widgetMaterialLabel(sw.mat), labelX, 28, 14, sw.ink, true, cardW-labelX-16).IgnoreInput(true)
			Label(c, widgetMaterialEnglish(sw.mat), labelX, 53, 11, sw.sub, false, cardW-labelX-16).IgnoreInput(true)
			if on {
				ui.Box(c).Absolute().Left(cardW - 26).Top(10).Width(16).Height(16).Radius(8).
					Background(Col(0x0088FF)).IgnoreInput(true)
				CenteredText(c, "✓", cardW-26, 10, 16, 16, 10, 0xFFFFFF, true).IgnoreInput(true)
			}
		})
	}
	return top + stageH
}

// widgetMaterialEnglish 返回材质英文副标题。
func widgetMaterialEnglish(key string) string {
	for _, m := range widgetMaterials {
		if m.key == key {
			return m.en
		}
	}
	return ""
}

// widgetScheme is the fixed presentation of one preview style: color scheme plus
// the corner and type language of the matching Rust theme module.
type widgetScheme struct {
	colors   themes.Scheme
	face     string  // preferred font stack, empty for the app default
	serif    string  // serif face for large display lines (Gallery), empty to skip
	radius   float32 // panel corner radius (widgets.rs panel)
	terminal bool    // square panels without the hairline stroke
	pixel    bool    // fixed-size label ramp (widgets.rs label pixel branch)
	sharp    bool    // square record art and flat fills
}

// widgetStyleScheme resolves one style's scheme: Original uses the live palette,
// the others use the fixed schemes of miuix.rs / terminal.rs / pixel.rs / swiss.rs.
func widgetStyleScheme(style int, p *Palette) *widgetScheme {
	return &widgetScheme{colors: p.Scheme, face: UIFont, radius: 24}
}

// widgetPreview draws one widget's real content into a scaled container at (x, y):
// the interior renders at its 1:1 desktop size (pw×ph from Size::dimensions) and
// the container applies the gallery scale, like the Rust append transform.
func (a *App) widgetPreview(c *ui.Context, p *Palette, kind, size string, styleIndex int, x, y, w, h float32) {
	a.appleDesktopPreview(c, p, kind, size, x, y, w, h)
}

// widgetCardBody ports desktop_cards.rs fn card for the six native cards.
func (a *App) widgetCardBody(c *ui.Context, ws *widgetScheme, kind, size string, ix, iy, iw, ih float32) {
	s := &ws.colors
	bg := s.Container
	if kind == "focus" {
		bg = s.TertiaryContainer
	} else if kind == "music" {
		bg = s.PrimaryContainer
	}
	wPanel(c, ws, ix, iy, iw, ih, bg)
	x, y := ix+16, iy+16
	w := iw - 32
	big := size == "large"
	small := size == "small"
	wLabel(c, ws, kindLabel(kind), x, y, 12, s.OnSurfaceVariant, true, w)
	switch kind {
	case "clock":
		a.widgetClock(c, ws, x, y, w, ix, iy, iw, big, small)
	case "calendar":
		a.widgetCalendar(c, ws, x, y+22, w, ih-54, big)
	case "todos":
		a.widgetTodos(c, ws, x, y, w, ix, iy, ih, big, small)
	case "focus":
		a.widgetFocus(c, ws, x, y, w, ix, iy, iw, ih, big, small)
	case "music":
		a.widgetMusic(c, ws, x, y, w, ix, iy, iw, ih, big, small)
	case "system":
		a.widgetSystem(c, ws, x, y, w, ix, iy, ih, big, small)
	}
}

// widgetClock renders Kind::Clock: the large time, the date line and, on the
// large size, the analog face at 239 below the panel top (desktop_cards.rs).
func (a *App) widgetClock(c *ui.Context, ws *widgetScheme, x, y, w, ix, iy, iw float32, big, small bool) {
	s := &ws.colors
	now := time.Now()
	hour, minute := now.Hour(), now.Minute()
	wLabel(c, ws, twoDigits(hour)+":"+twoDigits(minute), x, y+31,
		boolSize(small, 34, 48), s.OnSurface, true, w)
	month, day := int(now.Month()), now.Day()
	wLabel(c, ws, itoa(month)+"月"+itoa(day)+"日 · "+widgetWeekdayLabel(now.Year(), month, day),
		x, y+boolSize(small, 88, 102), 11, s.OnSurfaceVariant, false, w)
	if !big {
		return
	}
	cx := ix + iw/2
	cy := iy + 239
	ui.Box(c).Absolute().Left(cx - 66).Top(cy - 66).Width(132).Height(132).
		Radius(66).Background(Col(s.High))
	for i := 0; i < 12; i++ {
		deg := float64(i) * 30
		rad := deg * math.Pi / 180
		ui.Box(c).Absolute().
			Left(cx+float32(math.Sin(rad)*59)-1).Top(cy-float32(math.Cos(rad)*59)-3).
			Width(2).Height(6).Radius(1).Background(Col(s.OnSurfaceVariant)).
			TransformOrigin(0.5, 0.5).Rotate(float32(deg))
	}
	// Hour and minute hands, rotated bars pinned at the face center.
	wHand(c, cx, cy, 34, 4, float64(hour%12)*30+float64(minute)*0.5, s.OnSurface)
	wHand(c, cx, cy, 49, 3, float64(minute)*6, s.Primary)
	ui.Box(c).Absolute().Left(cx - 4).Top(cy - 4).Width(8).Height(8).
		Radius(4).Background(Col(s.Primary))
}

// wHand draws one clock hand: a bar standing on the face center, rotated clockwise.
func wHand(c *ui.Context, cx, cy, length, width float32, degrees float64, rgb uint32) {
	ui.Box(c).Absolute().Left(cx-width/2).Top(cy-length).Width(width).Height(length).
		Radius(width/2).Background(Col(rgb)).
		TransformOrigin(0.5, 1).Rotate(float32(degrees))
}

// widgetCalendar renders Kind::Calendar: month header and the day grid with a
// filled pill on today (desktop_cards.rs).
func (a *App) widgetCalendar(c *ui.Context, ws *widgetScheme, x, y, w, h float32, big bool) {
	drawWidgetCalendar(c, ws, x, y, w, h, time.Now(), big)
}

func drawWidgetCalendar(c *ui.Context, ws *widgetScheme, x, y, w, h float32, now time.Time, big bool) {
	s := &ws.colors
	year, month, day := now.Year(), int(now.Month()), now.Day()
	wLabel(c, ws, itoa(year)+" 年 "+itoa(month)+" 月", x, y,
		boolSize(big, 22, 18), s.Primary, true, w)
	cw := w / 7
	top := y + boolSize(big, 45, 32)
	headerH := boolSize(big, 24, 14)
	first, days := widgetFirstWeekday(year, month), widgetDaysInMonth(year, month)
	rows := (first + days + 6) / 7
	ch := (y + h - top - headerH) / float32(rows)
	for i, head := range [7]string{"一", "二", "三", "四", "五", "六", "日"} {
		wCenter(c, ws, head, x+float32(i)*cw, top, cw, headerH, boolSize(big, 12, 10), s.OnSurfaceVariant, false)
	}
	for d := 1; d <= days; d++ {
		n := first + d - 1
		cellX := x + float32(n%7)*cw
		cellY := top + headerH + float32(n/7)*ch
		today := d == day
		if today {
			ui.Box(c).Absolute().Left(cellX + 1).Top(cellY).Width(cw - 2).Height(ch).
				Radius(ch / 2).Background(Col(s.Primary))
		}
		ink, bold := s.OnSurface, false
		if today {
			ink, bold = s.OnPrimary, true
		}
		wCenter(c, ws, itoa(d), cellX, cellY, cw, ch, boolSize(big, 15, 10), ink, bold)
	}
}

// widgetTodos renders Kind::Todos: the pending count, the next rows and the add
// button (desktop_cards.rs; live todo items, "清爽的一天" when empty).
func (a *App) widgetTodos(c *ui.Context, ws *widgetScheme, x, y, w, ix, iy, ih float32, big, small bool) {
	s := &ws.colors
	now, _ := a.todoNow()
	items := []goTodo{}
	for _, t := range a.todoItems() {
		if !todoDone(t, now) {
			items = append(items, t)
		}
	}
	sort.Slice(items, func(i, j int) bool {
		if items[i].Date != items[j].Date {
			return items[i].Date < items[j].Date
		}
		return items[i].Time < items[j].Time
	})
	wLabel(c, ws, itoa(len(items))+" 件小事", x, y+24,
		boolSize(small, 22, 27), s.OnSurface, true, w)
	if len(items) == 0 {
		wLabel(c, ws, "清爽的一天", x, y+71, 14, s.OnSurfaceVariant, false, w)
	}
	rows := 1
	if big {
		rows = 4
	}
	for i := 0; i < len(items) && i < rows; i++ {
		ty := y + 67 + float32(i)*50
		Icon(c, "check", x-2, ty+6, 24, s.OnSurfaceVariant)
		wLabel(c, ws, items[i].Title, x+33, ty+7, 13, s.OnSurface, true, w-37)
	}
	wButton(c, ws, x, iy+ih-44, w, 30, "添加待办", "add", true)
}

// widgetFocus renders Kind::Focus: the timer clock, optional subtitle, primary
// action button and the reset control (desktop_cards.rs).
func (a *App) widgetFocus(c *ui.Context, ws *widgetScheme, x, y, w, ix, iy, iw, ih float32, big, small bool) {
	s := &ws.colors
	timer := a.currentTimer()
	clock := "25:00"
	if timer != nil {
		clock = timerClock(timer)
	}
	wLabel(c, ws, clock, x, y+27, boolSize(small, 32, 43), s.OnSurface, true, w)
	if big {
		// Big cards carry the subtitle line between clock and button.
		subtitle := "25 分钟专注 · 5 分钟休息"
		if timer != nil {
			subtitle = timerSubtitle(timer)
		}
		wLabel(c, ws, subtitle, x, y+111, 13, s.OnSurfaceVariant, false, w)
	}
	label, icon := "开始专注", "play_arrow"
	if timer != nil {
		switch timerPrimaryAction(timer) {
		case "pause":
			label, icon = "暂停", "pause"
		case "resume":
			label, icon = "继续", "play_arrow"
		case "next":
			label, icon = "下一阶段", "skip_next"
		default:
			label = "重新开始"
		}
	}
	bw := w
	if !small {
		bw = w - 44
	}
	wButton(c, ws, x, iy+ih-53, bw, 38, label, icon, false)
	if !small {
		Icon(c, "restart_alt", ix+iw-52+7, iy+ih-55+7, 24, s.OnSurfaceVariant)
	}
}

// widgetMusic renders Kind::Music: cover disc, track line, transport and — on the
// large size — the current lyric line and the progress bar (desktop_cards.rs).
func (a *App) widgetMusic(c *ui.Context, ws *widgetScheme, x, y, w, ix, iy, iw, ih float32, big, small bool) {
	s := &ws.colors
	cover := float32(64)
	if small {
		cover = 42
	}
	// views::record without artwork: flat disc with a music glyph.
	radius := float32(15)
	recordBg := s.SecondaryContainer
	if ws.sharp {
		radius, recordBg = 0, s.High
	} else if ws.face == "MiSans" {
		radius = 16
	}
	ui.Box(c).Absolute().Left(x).Top(y + 27).Width(cover).Height(cover).
		Radius(radius).Background(Col(recordBg))
	glyph := cover * 0.32
	Icon(c, "music_note", x+(cover-glyph)/2, y+27+(cover-glyph)/2, glyph, s.OnSurfaceVariant)
	tx, ty, tw := x, y+73, w
	if !small {
		tx, ty, tw = x+cover+12, y+30, w-cover-12
	}
	wLabel(c, ws, a.trackTitle(), tx, ty, boolSize(small, 13, 17), s.OnPrimaryContainer, true, tw)
	if !small {
		wLabel(c, ws, a.trackArtist(), tx, ty+30, 12, s.OnPrimaryContainer, false, tw)
	}
	if big {
		line := stateString(a.lyricFrame(), "", "currentLine")
		if line == "" {
			line = "把耳朵交给音乐，把此刻留给自己。"
		}
		wLabel(c, ws, line, x, y+125, 16, s.OnPrimaryContainer, false, w)
		fraction, duration := a.mediaFraction()
		a.widgetProgress(c, ws, x, y+185, w, 24, fraction, fraction*duration, duration)
	}
	// Transport: prev / play-pause (filled accent) / next, centered on the card.
	by := iy + ih - 49
	bw, gap := float32(42), float32(18)
	if small {
		bw, gap = 36, 8
	}
	total := 3*bw + 2*gap
	bx := ix + iw/2 - total/2
	Icon(c, "skip_previous", bx+(bw-22)/2, by+(bw-22)/2, 22, s.OnSurface)
	ui.Box(c).Absolute().Left(bx + bw + gap).Top(by).Width(bw).Height(bw).
		Radius(bw / 2).Background(Col(s.Primary))
	playIcon := "play_arrow"
	if a.playing() {
		playIcon = "pause"
	}
	Icon(c, playIcon, bx+bw+gap+(bw-24)/2, by+(bw-24)/2, 24, s.OnPrimary)
	Icon(c, "skip_next", bx+2*(bw+gap)+(bw-22)/2, by+(bw-22)/2, 22, s.OnSurface)
}

// widgetProgress draws the static music progress line with its time labels
// (views.rs progress on the disabled slider look).
func (a *App) widgetProgress(c *ui.Context, ws *widgetScheme, x, y, w, h float32, fraction, pos, duration float64) {
	s := &ws.colors
	mid := y + h/2 - 2.5
	ui.Box(c).Absolute().Left(x).Top(mid).Width(float32(w)).Height(5).Radius(2.5).
		Background(AlphaCol(s.Outline, 0.4))
	ui.Box(c).Absolute().Left(x).Top(mid).Width(w * float32(clamp01(fraction))).Height(5).
		Radius(2.5).Background(AlphaCol(s.Primary, 0.4))
	wLabel(c, ws, widgetFormatTime(pos), x, y+h+2, 11, s.OnSurfaceVariant, false, 80)
	e := ui.Box(c).Absolute().Left(x + w - 90).Top(y + h + 2).Width(90).Justify(ui.End)
	e.Children(func() {
		line := ui.Text(c, widgetFormatTime(duration)).FontSize(11).
			FixedLineHeight(LineHeight(11)).TextColor(Col(s.OnSurfaceVariant)).SingleLine()
		if ws.face != "" {
			line.Font(ws.face)
		}
	})
}

// widgetSystem renders Kind::System: CPU / memory / battery rows with meter bars
// on the large size and the memory footnote (desktop_cards.rs).
func (a *App) widgetSystem(c *ui.Context, ws *widgetScheme, x, y, w, ix, iy, ih float32, big, small bool) {
	s := &ws.colors
	m := a.widgetSystemMetrics()
	entries := []struct {
		title string
		value float64
		has   bool
	}{
		{"CPU", m.cpu, m.hasCPU},
		{"内存", m.memory, m.hasMemory},
		{"电池", m.battery, m.hasBattery},
	}
	count := 3
	if small {
		count = 2
	}
	for i := 0; i < count; i++ {
		entry := entries[i]
		ty := y + 31 + float32(i)*boolSize(big, 78, 34)
		wLabel(c, ws, entry.title, x, ty, 12, s.OnSurfaceVariant, false, 65)
		text := "暂无读数"
		if entry.has {
			text = itoa(int(math.Round(entry.value))) + "%"
		}
		wLabel(c, ws, text, x+boolSize(small, 54, 82), ty,
			boolSize(big, 22, 15), s.OnSurface, true, w-60)
		if big {
			ui.Box(c).Absolute().Left(x).Top(ty + 36).Width(w).Height(7).
				Radius(3).Background(Col(s.High))
			if entry.has {
				fw := float32(math.Max(math.Min(entry.value, 100), 0)) / 100 * w
				ui.Box(c).Absolute().Left(x).Top(ty + 36).Width(fw).Height(7).
					Radius(3).Background(Col(s.Primary))
			}
		}
	}
	if big {
		footer := "等待系统读数"
		if m.hasSizes {
			footer = fmt.Sprintf("内存 %.1f / %.1f GiB", m.usedGiB, m.totalGiB)
		}
		wLabel(c, ws, footer, x, iy+ih-43, 12, s.OnSurfaceVariant, false, w)
	}
}

// Missing telemetry stays unknown; preview defaults must never become live data.
type widgetMetricsSnapshot struct {
	cpu, memory, battery float64
	usedGiB, totalGiB    float64
	hasCPU, hasMemory    bool
	hasBattery, hasSizes bool
	power                bool
}

func (a *App) widgetSystemMetrics() widgetMetricsSnapshot {
	m := widgetMetricsSnapshot{}
	if a.State == nil {
		return m
	}
	raw, ok := a.State["systemMetrics"].(map[string]any)
	if !ok {
		return m
	}
	if v, ok := stateFloat(raw, "cpuPercent"); ok {
		m.cpu, m.hasCPU = v, true
	}
	if v, ok := stateFloat(raw, "memoryPercent"); ok {
		m.memory, m.hasMemory = v, true
	}
	if v, ok := stateFloat(raw, "batteryPercent"); ok {
		m.battery, m.hasBattery = v, true
	}
	used, uok := stateFloat(raw, "memoryUsedGiB")
	total, tok := stateFloat(raw, "memoryTotalGiB")
	m.usedGiB, m.totalGiB, m.hasSizes = used, total, uok && tok
	if v, ok := raw["externalPower"].(bool); ok {
		m.power = v
	}
	return m
}

// runningTimers counts timers currently running (widget_extras.rs Today).
func (a *App) runningTimers() int {
	if a.State == nil {
		return 0
	}
	n := 0
	raw, _ := a.State["timers"].([]any)
	for _, t := range raw {
		if timer, ok := t.(map[string]any); ok && stateBool(timer, "running") {
			n++
		}
	}
	return n
}

// widgetRows lists the desktop widgets with size chips, material chips and remove (gallery tail).
func (a *App) widgetRows(c *ui.Context, p *Palette, x, y, w float32) float32 {
	raw, _ := a.State["desktopWidgets"].([]any)
	displays := displayChoices(a.State)
	stackCounts := map[string]int{}
	for _, item := range raw {
		if widget, ok := item.(map[string]any); ok {
			if sid := stateString(widget, "", "stackId"); sid != "" {
				stackCounts[sid]++
			}
		}
	}
	for _, item := range raw {
		widget, ok := item.(map[string]any)
		if !ok {
			continue
		}
		id, _ := widget["id"].(string)
		kind := stateString(widget, "", "kind")
		size := resolvedWidgetSize(kind, stateString(widget, "medium", "size"))
		curMat := normalizeWidgetMaterial(stateString(widget, "", "material"), a.Prefs.Dark)
		opacity := 1.0
		if v, ok := stateFloat(widget, "opacity"); ok {
			opacity = v
			if _, scaled := widget["scale"]; !scaled && math.Abs(v-.88) < .001 {
				opacity = 1
			}
		}
		hidden, _ := widget["hidden"].(bool)
		stackID := stateString(widget, "", "stackId")
		t := theme60(p)
		card60(c, &t, x, y, w, 132, themes.RadiusCard60)
		heading60(c, fmt.Sprintf("%s · %s · %s", kindLabel(kind), widgetSizeGrid(size), widgetMaterialLabel(curMat)),
			x+22, y+16, 15, t.text, w-300)
		label60(c, fmt.Sprintf("%s · 透明度 %d%% · 拖动调整位置", widgetDisplayLabel(displays, widget), int(math.Round(opacity*100))),
			x+22, y+42, 12, t.secondary, 400, w-300)
		if stackCounts[stackID] >= 2 {
			Button60(c, &t, "wr-stack-"+id, x+w-346, y+12, 92, 28, "智能叠放 ("+itoa(stackCounts[stackID])+")", "", 3, true, func() {
				a.command("widgetUpdate", map[string]any{"id": id, "stackId": "", "stackOrder": 0})
			}).Label("wr-stack-" + id)
		}
		iconButton60(c, &t, "编辑桌面组件 "+id, x+w-238, y+12, 40, 40, "edit", false, true, func() { a.openWidgetEditor(id) })
		iconButton60(c, &t, "移除桌面组件 "+id, x+w-196, y+12, 40, 40, "delete", false, true, func() {
			a.command("widgetRemove", map[string]any{"id": id})
		})
		toggle60(c, &t, "显示桌面组件 "+id, x+w-78, y+18, !hidden, func() {
			a.command("widgetUpdate", map[string]any{"id": id, "hidden": !hidden})
		})
		for i, sz := range widgetSizes[:widgetSizeOptions(kind)] {
			sz := sz
			Chip(c, p, "wr-"+id+sz.key, x+22+float32(i)*78, y+82, 72, 32, sz.label,
				size == sz.key, func() {
					a.command("widgetUpdate", map[string]any{"id": id, "size": sz.key})
				})
		}
		segmented60(c, &t, sizeLabels, x+22, y+82, 228, 32, sizeSel, func(i int) {
			a.command("widgetUpdate", map[string]any{"id": id, "size": widgetSizes[i].key})
		})
		label60(c, "材质", x+278, y+90, 12, t.secondary, 500, 64)
		matLabels := make([]string, len(widgetMaterials))
		matSel := -1
		for i, mat := range widgetMaterials {
			matLabels[i] = mat.label
			if curMat == mat.key {
				matSel = i
			}
		}
		segmented60(c, &t, matLabels, x+342, y+82, 180, 32, matSel, func(i int) {
			a.command("widgetUpdate", map[string]any{"id": id, "material": widgetMaterials[i].key})
		})
		y += 144
	}
	return y
}

func kindLabel(kind string) string {
	for _, k := range widgetKindLabels {
		if k.kind == kind {
			return k.label
		}
	}
	return kind
}
