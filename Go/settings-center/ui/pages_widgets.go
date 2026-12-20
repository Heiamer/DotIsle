// The widgets page: library catalog, search/category filters, size/material/opacity
// controls, and the list of placed desktop widgets. Gallery card previews render
// through nativeWidgetPreview.
package ui

import (
	"fmt"
	"math"
	"strings"

	"dotisle/settings/i18n"
	"dotisle/settings/prefs"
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

// 桌面小组件提供经典纯黑/纯白（solidDark/solidLight）及可选 ColorOS 17（couiLight/couiDark）主题。
// 旧版 m3eLight/m3eDark 自动映射为 couiLight/couiDark；lumen/acrylic 按系统深浅色回落。
var widgetMaterials = []struct {
	key, label, en string
}{
	{"solidDark", "纯黑曜石", "Solid Dark"},
	{"solidLight", "纯白极简", "Solid Light"},
	{"couiLight", "ColorOS 浅色", "ColorOS Light"},
	{"couiDark", "ColorOS 深色", "ColorOS Dark"},
}

// normalizeWidgetMaterial 把持久化材质键收敛到受支持的四档主题。
func normalizeWidgetMaterial(key string, dark bool) string {
	return prefs.NormalizeWidgetMaterial(key, dark)
}

// couiWidgetPreviewBaseRadiusDP 对齐 suqi8/coui 卡片 24dp 基准圆角，预览阶段按缩放比例等比换算。
const couiWidgetPreviewBaseRadiusDP float32 = 24

// widgetThemePreviewSpec 描述桌面小组件主题预览卡片的颜色与圆角规格。
// 仅对 couiLight / couiDark 启用 suqi8/coui（浅白 #FFFFFF / 深 #1AFFFFFF + 主色 #0080FF/#1A8CFF + 24dp 比例圆角）；
// 42 款经典 solidLight / solidDark 保持原有原生预览与配置能力 100% 不变。
type widgetThemePreviewSpec struct {
	isCoui          bool
	stageBg         uint32
	cardSurfaceRGB  uint32
	cardSurfaceA    float64
	cardBackdropRGB uint32
	hasBackdrop     bool
	accentRGB       uint32
	borderRGB       uint32
	borderA         float64
	textRGB         uint32
	baseRadiusDP    float32
}

func widgetThemePreviewForMaterial(material string) widgetThemePreviewSpec {
	switch material {
	case "couiLight":
		return widgetThemePreviewSpec{
			isCoui:         true,
			stageBg:        0xF0F1F2,
			cardSurfaceRGB: 0xFFFFFF,
			cardSurfaceA:   1.0,
			accentRGB:      0x0080FF,
			borderRGB:      0x000000,
			borderA:        0.08,
			textRGB:        0x1A1A1A,
			baseRadiusDP:   couiWidgetPreviewBaseRadiusDP,
		}
	case "couiDark":
		return widgetThemePreviewSpec{
			isCoui:          true,
			stageBg:         0x000000,
			cardBackdropRGB: 0x000000,
			hasBackdrop:     true,
			cardSurfaceRGB:  0xFFFFFF,
			cardSurfaceA:    float64(0x1A) / 255,
			accentRGB:       0x1A8CFF,
			borderRGB:       0xFFFFFF,
			borderA:         0.14,
			textRGB:         0xF2F2F2,
			baseRadiusDP:    couiWidgetPreviewBaseRadiusDP,
		}
	default:
		return widgetThemePreviewSpec{}
	}
}

// scaledRadius 按预览缩放比例返回等比圆角（基于 24dp 基准圆角）。
func (s widgetThemePreviewSpec) scaledRadius(scale float32) float32 {
	if !s.isCoui || s.baseRadiusDP <= 0 {
		return 0
	}
	if scale <= 0 {
		return s.baseRadiusDP
	}
	r := s.baseRadiusDP * scale
	if r < 8 {
		r = 8
	}
	return r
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

	searchX := x + w - pad - searchW
	searchShell := ui.Box(c.Key("wl-search-shell")).Absolute().Left(searchX).Top(y + 16).Width(searchW).Height(34).Radius(17).
		Background(Col(t.inset)).IgnoreInput(true)
	if c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99 {
		searchShell.Border(1, Col(t.border))
	} else if t.dark {
		searchShell.Border(1, AlphaCol(0xFFFFFF, 0.10))
	}
	c.Key("wl-search")
	searchInput := ui.TextInputBase(c, &a.widgetLibraryState().query).
		Absolute().Left(searchX+14).Top(y+16).Width(searchW-28).Height(34).FixedLineHeight(18).
		Label("搜索组件").Font(UIFont).FontSize(12).TextColor(Col(t.text)).
		Placeholder("搜索组件名称").Background(ui.Transparent).Border(0, ui.Transparent)
	applyRecessedInputFocusRing(&searchShell, &searchInput, tokens60FocusRingColor(&t), false)

	// Hairline divider between Row 1 and Row 2.
	rule60(c, &t, x+pad, y+64, innerW)

	// Row 2: compact size pills, single inline material toggle, and opacity slider.
	narrow := w < 760
	rx := x + pad
	if !narrow {
		label60(c, "尺寸", rx, y+90, 12, t.secondary, 600, 32)
		rx += 38
	}
	sizeWidths := [3]float32{64, 64, 80}
	sizeGap := float32(6)
	if narrow {
		sizeWidths = [3]float32{52, 52, 64}
		sizeGap = 4
	}
	sizeLabels := make([]string, len(widgetSizes))
	sizeSel := 0
	curSize := a.widgetLibrarySize()
	for i, sz := range widgetSizes {
		sizeLabels[i] = sz.label + " " + widgetSizeGrid(sz.key)
		if curSize == sz.key {
			sizeSel = i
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

	return y + panelH
}

// boolColor returns a when flag is true, otherwise b.
func boolColor(flag bool, a, b uint32) uint32 {
	if flag {
		return a
	}
	return b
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
		sizeCount := widgetSizeOptions(kind)
		sizeLabels := make([]string, sizeCount)
		sizeSel := -1
		for i, sz := range widgetSizes[:sizeCount] {
			sizeLabels[i] = sz.label
			if size == sz.key {
				sizeSel = i
			}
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
