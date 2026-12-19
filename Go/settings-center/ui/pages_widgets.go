// The widgets page: library catalog, search/category filters, size/material/opacity
// controls, and the list of placed desktop widgets. Gallery card previews render
// through nativeWidgetPreview.
package ui

import (
	"fmt"
	"math"
	"strings"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

// widgetLibraryEntry is one searchable library kind. Labels are Chinese display
// names; kind is the serde camelCase value used in the widgetAdd payload.
type widgetLibraryEntry struct{ kind, label string }

// widgetLibraryState holds page-local search and selection state. It lives outside
// App.State because TextInput needs a stable string pointer across state packets.
type widgetLibraryState struct {
	query    string
	selected string
	previews map[widgetPreviewKey]widgetPreviewResult
	pending  bool
}

func (a *App) widgetLibraryState() *widgetLibraryState {
	if a.widgetLibrary == nil {
		a.widgetLibrary = &widgetLibraryState{}
	}
	return a.widgetLibrary
}

// widgetKindLabel returns the Chinese display name for a kind key.
func widgetKindLabel(kind string) string {
	for _, entry := range widgetKindLabels {
		if entry.kind == kind {
			return entry.label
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
			return m.label
		}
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

// widgetCategoryOf 将 26 种组件归入 A4 小组件库的四个筛选胶囊。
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

// widgetKindDefaultSize mirrors Kind::default_size: the six square-first kinds open
// at 1×1, everything else at 2×1.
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

// widgetLibraryPanel 复刻 A4「控制中心 · 桌面小组件库」顶部控制区：
// 分类胶囊、Apple 16px 尺寸规格、两档材质与透明度滑杆、添加到桌面。
func (a *App) widgetLibraryPanel(c *ui.Context, p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	const panelH float32 = 312
	card60(c, &t, x, y, w, panelH, themes.RadiusCard60)
	heading60(c, "桌面小组件库", x+24, y+18, 17, t.text, w-340)
	// 真实搜索：中文名称与 kind 键都参与匹配；字段固定在卡片右缘内，窄宽度时收缩。
	searchW := widgetLibrarySearchWidth(w)
	searchX := x + w - 24 - searchW
	ui.Box(c).Absolute().Left(searchX).Top(y+16).Width(searchW).Height(34).Radius(themes.RadiusControl60).
		Background(Col(t.inset)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)).IgnoreInput(true)
	c.Key("wl-search")
	ui.TextInputBase(c, &a.widgetLibraryState().query).
		Absolute().Left(searchX+14).Top(y+24).Width(searchW-28).Height(18).FixedLineHeight(18).
		Label("搜索组件").Font(UIFont).FontSize(12).TextColor(Col(t.text)).
		Placeholder("搜索组件名称或 kind").Background(ui.Transparent).Border(0, ui.Transparent).FocusRing(false)

	categories := []struct {
		key, label string
	}{
		{"全部", "全部 (26)"},
		{"效率与日程", "效率与日程"},
		{"音乐与桌搭", "音乐与桌搭"},
		{"硬件与性能", "硬件与性能"},
	}
	catLabels := make([]string, len(categories))
	catSelected := 0
	currentCat := a.widgetLibraryCategory()
	for i, cat := range categories {
		catLabels[i] = cat.label
		if currentCat == cat.key {
			catSelected = i
		}
	}
	catW := min(w-48, (108+126*3)*widgetLibraryCategoryScale(w)+24)
	segmented60(c, &t, catLabels, x+24, y+62, catW, 32, catSelected, func(i int) {
		a.setWidgetLibraryValue("_category", categories[i].key)
	})

	// Resolve the explicit selection against what is visible after the category
	// and query filters; an empty result clears it so Add cannot add a hidden kind.
	entries := a.widgetLibraryEntries()
	selectedKind, hasSelection := a.widgetLibrarySelectedKind(entries)
	selectedLabel := "未选择组件"
	if hasSelection {
		selectedLabel = "已选：" + widgetKindLabel(selectedKind)
	}

	colGap := float32(26)
	leftW := (w - 48 - colGap) / 2
	rightX := x + 24 + leftW + colGap
	rightW := w - 24 - (rightX - x)

	heading60(c, "尺寸规格（Apple 半格网格 · R38）", x+24, y+106, 12, t.text, leftW)
	cardW := (leftW - 20) / 3
	for i, sz := range widgetSizes {
		sz := sz
		bx := x + 24 + float32(i)*(cardW+10)
		by := y + 128
		selected := a.widgetLibrarySize() == sz.key
		cardBg := t.inset
		if selected {
			cardBg = t.rowActive
		}
		card := ui.ButtonBase(c).Key("wl-size-" + sz.key).Absolute().Left(bx).Top(by).Width(cardW).Height(80).
			Radius(themes.RadiusControl60).Background(Col(cardBg)).Label(sz.label + " " + widgetSizeGrid(sz.key)).Cursor(ui.CursorPointer)
		if selected {
			card.Border(1.5, Col(t.blue))
		} else {
			card.Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
		}
		if card.Clicked() {
			a.setWidgetLibraryValue("_defaultSize", sz.key)
			a.setWidgetLibraryValue("_sizeOverride", "1")
		}
		card.Children(func() {
			pw, ph := float32(34), float32(34)
			if sz.key == "medium" {
				pw, ph = 62, 30
			} else if sz.key == "large" {
				pw, ph = 44, 44
			}
			previewBorder := AlphaCol(t.spec.BorderSurface.RGB, max(t.spec.BorderSurface.Alpha, 0.16))
			if selected {
				previewBorder = AlphaCol(t.blue, 0.45)
			}
			ui.Box(c).Absolute().Left((cardW-pw)/2).Top(12).Width(pw).Height(ph).Radius(themes.RadiusTag60).
				Background(Col(t.surface)).Border(1, previewBorder).IgnoreInput(true)
			weight := 400
			if selected {
				weight = 500
			}
			centered60(c, sz.label+" "+widgetSizeGrid(sz.key), 0, 54, cardW, 20, 12,
				boolColor(selected, t.blue, t.secondary), weight).IgnoreInput(true)
		})
	}

	opacity := a.widgetLibraryOpacity()
	heading60(c, fmt.Sprintf("材质与透明度 (%d%%)", int(math.Round(opacity*100))), rightX, y+106, 12, t.text, rightW)
	matLabels := make([]string, len(widgetMaterials))
	matSelected := 0
	currentMat := a.widgetLibraryMaterial()
	for i, mat := range widgetMaterials {
		matLabels[i] = mat.label
		if currentMat == mat.key {
			matSelected = i
		}
	}
	segmented60(c, &t, matLabels, rightX, y+128, rightW, 34, matSelected, func(i int) {
		a.setWidgetLibraryValue("_material", widgetMaterials[i].key)
	})
	// The Slider works in 0..1 fractions; the committed 5..100% value and this
	// callback are exact inverse mappings so the thumb does not move next frame.
	slider60(c, &t, "WidgetLibraryOpacity", rightX, y+172, rightW-48, 26,
		widgetLibraryOpacityFraction(opacity), 0, 1, func(fraction float64) {
			a.setWidgetLibraryValue("_opacity", fmt.Sprintf("%.2f", widgetLibraryOpacityValue(fraction)))
		})
	rightLabel60(c, fmt.Sprintf("%d%%", int(math.Round(opacity*100))), rightX+rightW-44, y+176, 44, 12, t.secondary, true)

	rule60(c, &t, x+24, y+panelH-66, w-48)
	label60(c, "右键编辑数值与外观，拖动可调整位置", x+24, y+panelH-38, 12, t.secondary, 400, w-260)
	if w >= 560 {
		label60(c, selectedLabel, x+w-24-132-12-160, y+panelH-38, 12, t.secondary, 400, 160)
	}
	Button60(c, &t, "+ 添加到桌面", x+w-24-132, y+panelH-50, 132, 34, "+ 添加到桌面", "", 0,
		a.widgetLibraryCanAdd(hasSelection), func() {
			kind, ok := a.widgetLibrarySelectedKind(a.widgetLibraryEntries())
			if !ok {
				return
			}
			a.command("widgetAdd", map[string]any{
				"kind": kind, "size": a.widgetLibrarySize(), "style": "original",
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
	t := theme60(p)
	heading60(c, "两档材质对比", x, y, 14, t.text, w)
	label60(c, "切换下方组件的预览外观。", x, y+24, 12, t.secondary, 400, w)
	top := y + 44
	stageH := float32(122)
	pad := float32(0)
	cardW := (w - pad*2 - 12) / 2
	cardTop := top + 10
	cardH := float32(102)
	darkSpec := themes.Tokens60(true)
	lightSpec := themes.Tokens60(false)
	type swatch struct {
		mat      string
		bg, line ui.Color
		ink, sub uint32
	}
	swatches := []swatch{
		{"solidDark", Col(darkSpec.BgSurface), AlphaCol(darkSpec.BorderSurface.RGB, 0.12), darkSpec.TextPrimary, darkSpec.TextSecondary},
		{"solidLight", Col(lightSpec.BgSurface), AlphaCol(lightSpec.BorderSurface.RGB, 0.10), lightSpec.TextPrimary, lightSpec.TextSecondary},
	}
	for i, sw := range swatches {
		sw := sw
		bx := x + pad + float32(i)*(cardW+12)
		on := a.widgetLibraryMaterial() == sw.mat
		btn := ui.ButtonBase(c).Key("wl-showcase-" + sw.mat).Absolute().Left(bx).Top(cardTop).Width(cardW).Height(cardH).
			Radius(14).Background(sw.bg).Cursor(ui.CursorPointer).Label("切换材质 " + widgetMaterialLabel(sw.mat))
		if on {
			btn.Border(2, Col(t.blue))
		} else {
			btn.Border(1, sw.line)
		}
		if btn.Clicked() {
			a.setWidgetLibraryValue("_material", sw.mat)
		}
		btn.Children(func() {
			heading60(c, a.now60().Format("15:04"), 16, 10, 27, sw.ink, cardW-44).IgnoreInput(true)
			heading60(c, widgetMaterialLabel(sw.mat), 16, 51, 13, sw.ink, cardW-32).IgnoreInput(true)
			label60(c, widgetMaterialEnglish(sw.mat), 16, 73, 12, sw.sub, 400, cardW-32).IgnoreInput(true)
			if on {
				ui.Box(c).Absolute().Left(cardW - 28).Top(10).Width(18).Height(18).Radius(9).
					Background(Col(t.blue)).IgnoreInput(true)
				centered60(c, "✓", cardW-28, 10, 18, 18, 12, t.onBlue, 600).IgnoreInput(true)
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
		size := stateString(widget, "medium", "size")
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
		heading60(c, fmt.Sprintf("%s %s · %s · %s", kindLabel(kind), kind, widgetSizeGrid(size), widgetMaterialLabel(curMat)),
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
		toggle60(c, &t, x+w-78, y+18, !hidden, func() {
			a.command("widgetUpdate", map[string]any{"id": id, "hidden": !hidden})
		}).Label("显示桌面组件 " + id)
		sizeLabels := make([]string, len(widgetSizes))
		sizeSel := -1
		for i, sz := range widgetSizes {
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
