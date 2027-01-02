// 桌面小组件画廊与布局设置，预览复用原生渲染。
package ui

import (
	"dotisle/settings/desktop"
	"dotisle/settings/themes"
	"fmt"
	mygostyle "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"math"
	"strings"
)

// widgetLibraryEntry is one searchable library kind. Labels are Chinese display
// names; kind is the serde camelCase value used in the widgetAdd payload.
type widgetLibraryEntry struct{ kind, label string }

// widgetLibraryState holds page-local search and selection state. It lives outside
// App.State because TextInput needs a stable string pointer across state packets.
type widgetLibraryState struct {
	query      string
	selected   string
	cardColors map[string]string
	previews   map[widgetPreviewKey]widgetPreviewResult
	pending    bool
	previewGen uint64
	previewRev *ui.Signal[uint64]
	slotSigs   map[string]*ui.Signal[uint64]
	sched      *widgetPreviewScheduler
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
	if label, ok := widgetLegacyKindLabels[kind]; ok {
		return label
	}
	return kind
}

// 向下兼容旧版持久化组件中文名称映射（不占新组件库网格，已摆放组件仍正常显示）
var widgetLegacyKindLabels = map[string]string{
	"note": "便签", "anniversary": "纪念日倒数", "today": "今日概览",
	"battery": "电量", "storage": "存储空间", "worldClock": "世界时钟",
	"launcher": "快捷启动", "focusStats": "专注统计", "schedule": "日程倒计时",
	"screenTime": "用机时长", "analogClock": "模拟表盘", "activityRings": "效率三环",
	"quickDock": "控制矩阵", "dropzone": "文件暂存台", "systemPro": "性能探针 Pro",
	"appFolder": "应用文件夹", "yearProgress": "年度进度", "pomodoro": "极简番茄钟",
	"habitTracker": "每日习惯打卡", "volumeSlider": "音量与亮度", "countdown": "事件倒计时",
	"uptime": "系统运行时长", "waterGoal": "饮水打卡", "shortcuts": "系统快捷",
	"cpuTemp": "硬件温度", "diskSpeed": "磁盘读写", "clipboard": "剪贴板速览",
	"whiteNoise": "白噪音氛围", "daylight": "昼夜日照", "miniCalendar": "极简周历",
	"glassClock": "透明玻璃时钟", "squareClock": "方形刻度表盘",
	"weatherForecast": "多维气象预报", "netQuality": "网络延迟监测",
	"declarative": "自定义声明式组件",
}

// 全量 50 款原生 Skia + Yoga 桌面小组件（效率与日程 21 / 音乐与桌搭 13 / 硬件与性能 16）。
var widgetKindLabels = []widgetLibraryEntry{
	// 核心精选主力（置顶展示）
	{"clock", "时钟"}, {"calendar", "日历"}, {"todos", "待办"},
	{"focus", "专注计时"}, {"weather", "天气"}, {"lunarCalendar", "公农历月历"},
	{"music", "音乐"}, {"vinylRecord", "黑胶唱片"}, {"moonPhase", "实时月相"},
	{"photoFrame", "桌面相框"}, {"quote", "杂志日签"},
	{"system", "系统状态"}, {"aiQuota", "AI 额度监控"}, {"wireless", "无线设备电量"},
	{"netSpeed", "实时网速"}, {"quickToggle", "极简微件开关"},
	// 扩展全量 34 款原生 Skia + Yoga 小组件
	{"analogClock", "模拟表盘"}, {"squareClock", "方形刻度表盘"}, {"glassClock", "透明玻璃时钟"},
	{"worldClock", "世界时钟"}, {"yearProgress", "年度进度"}, {"uptime", "系统运行时长"},
	{"note", "便签"}, {"anniversary", "纪念日倒数"}, {"countdown", "事件倒计时"},
	{"schedule", "日程倒计时"}, {"today", "今日概览"}, {"miniCalendar", "极简周历"},
	{"pomodoro", "极简番茄钟"}, {"focusStats", "专注统计"}, {"screenTime", "用机时长"},
	{"activityRings", "效率三环"}, {"habitTracker", "每日习惯打卡"}, {"waterGoal", "饮水打卡"},
	{"whiteNoise", "白噪音氛围"}, {"daylight", "昼夜日照"}, {"weatherForecast", "多维气象预报"},
	{"battery", "电量"}, {"storage", "存储空间"}, {"systemPro", "性能探针 Pro"},
	{"cpuTemp", "硬件温度"}, {"diskSpeed", "磁盘读写"}, {"netQuality", "网络延迟监测"},
	{"quickDock", "控制矩阵"}, {"shortcuts", "系统快捷"}, {"launcher", "快捷启动"},
	{"appFolder", "应用文件夹"}, {"volumeSlider", "音量与亮度"},
	{"clipboard", "剪贴板速览"}, {"dropzone", "文件暂存台"},
	{"polaroidMemories", "时光拍立得相册"}, {"aiAgentBoard", "AI Agent 看板"},
	{"flipClock", "拟物翻页时钟"},
}

// 桌面小组件提供 5 档材质，涵盖晶透玻璃、莫奈毛玻璃、彩色动态卡与纯色极简。
var widgetMaterials = []struct {
	key, label, en string
}{
	{"liquidGlass", "晶透玻璃", "Crystal Glass"},
	{"monetFrost", "莫奈毛玻璃", "Monet Frost"},
	{"colorCard", "彩色动态卡", "Color Card"},
	{"solidDark", "纯黑曜石", "Solid Dark"},
	{"solidLight", "纯白极简", "Solid Light"},
}

// normalizeWidgetMaterial 规范化材质键，向下兼容历史 lumen / acrylic 持久化键。
func normalizeWidgetMaterial(key string, dark bool) string {
	switch key {
	case "liquidGlass", "lumen", "Lumen":
		return "liquidGlass"
	case "monetFrost", "acrylic", "Acrylic":
		return "monetFrost"
	case "colorCard", "colorful":
		return "colorCard"
	case "solidDark":
		return "solidDark"
	case "solidLight":
		return "solidLight"
	}
	if dark {
		return "liquidGlass"
	}
	return "liquidGlass"
}

func widgetMaterialLabel(key string) string {
	for _, m := range widgetMaterials {
		if m.key == key {
			return m.label
		}
	}
	return "晶透玻璃"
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

// widgetLibraryCardColor 返回组件库中指定组件类型（kind）当前自定义的彩色动态卡色值（留空表示自动语义色）。
func (a *App) widgetLibraryCardColor(kind string) string {
	if kind == "" || a.widgetLibrary == nil || a.widgetLibrary.cardColors == nil {
		return ""
	}
	return strings.TrimSpace(a.widgetLibrary.cardColors[kind])
}

// setWidgetLibraryCardColor 按组件类型（kind）独立设置或清除画廊中的彩卡自定义颜色，并立即刷新对应预览。
func (a *App) setWidgetLibraryCardColor(kind, hex string) {
	if kind == "" {
		return
	}
	st := a.widgetLibraryState()
	if st.cardColors == nil {
		st.cardColors = map[string]string{}
	}
	hex = strings.TrimSpace(hex)
	if hex == "" {
		delete(st.cardColors, kind)
	} else {
		st.cardColors[kind] = hex
	}
	a.cancelPendingWidgetPreviews()
	a.Refresh()
}

// widgetDefaultCardColorRGB 返回某组件类型在彩色动态卡材质下的默认语义参考色（供取色板打开时初值对齐）。
func widgetDefaultCardColorRGB(kind string) uint32 {
	switch kind {
	case "weather", "weatherForecast", "daylight":
		return 0x2C76D6
	case "music", "vinylRecord":
		return 0xA92D4B
	case "hydration", "waterGoal":
		return 0x2D7FB8
	case "habitTracker", "uptime":
		return 0x256B54
	case "whiteNoise":
		return 0x245F70
	case "focus", "pomodoro":
		return 0xB44B32
	case "anniversary":
		return 0xB04865
	case "countdown", "yearProgress":
		return 0xA3682E
	case "quickToggle", "quickDock", "shortcuts", "launcher", "appFolder", "volumeSlider", "dropzone":
		return 0x354574
	case "quote", "polaroidMemories":
		return 0x423A63
	case "moonPhase", "aiQuota", "aiAgentBoard", "declarative":
		return 0x242D4A
	case "clock", "analogClock", "worldClock", "squareClock", "glassClock", "flipClock",
		"systemPro", "netSpeed", "netQuality", "diskSpeed", "cpuTemp", "activityRings":
		return 0x22242B
	case "note":
		return 0xFBF7EE
	default:
		return 0xF5F6FA
	}
}

// widgetAddPayload 构建 widgetAdd 命令参数，当材质为彩色动态卡且当前组件已自定义颜色时自动附带 config.cardColor。
func (a *App) widgetAddPayload(kind, size string) map[string]any {
	mat := a.widgetLibraryMaterial()
	payload := map[string]any{
		"kind":     kind,
		"size":     size,
		"style":    "original",
		"scale":    1.25,
		"material": mat,
		"opacity":  a.widgetLibraryOpacity(),
	}
	if mat == "colorCard" {
		if hex := a.widgetLibraryCardColor(kind); hex != "" {
			payload["config"] = map[string]any{"cardColor": hex}
		}
	}
	return payload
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
	case "calendar", "todos", "focus", "today", "schedule", "anniversary", "focusStats", "screenTime", "clock", "worldClock", "weather", "yearProgress", "pomodoro", "habitTracker", "countdown", "waterGoal", "clipboard", "miniCalendar", "glassClock", "lunarCalendar", "weatherForecast", "flipClock", "declarative":
		return "效率与日程"
	case "music", "quote", "photoFrame", "analogClock", "appFolder", "launcher", "note", "plugin", "volumeSlider", "whiteNoise", "daylight", "squareClock", "moonPhase", "vinylRecord", "polaroidMemories":
		return "音乐与桌搭"
	case "system", "battery", "storage", "wireless", "systemPro", "dropzone", "quickDock", "activityRings", "aiQuota", "netSpeed", "cpuTemp", "diskSpeed", "uptime", "shortcuts", "netQuality", "quickToggle", "aiAgentBoard":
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
	a.Refresh()
}

// widgetLibraryCanAdd gates the production add button on connection, capacity
// (48 placed widgets), and a resolved visible selection.
func (a *App) widgetLibraryCanAdd(hasSelection bool) bool {
	return a.widgetEditor == nil && a.Connected && a.widgetCount() < 48 && hasSelection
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
	case "clock", "calendar", "weather", "music", "system", "systemPro", "todos", "note", "worldClock", "aiQuota", "photoFrame", "appFolder", "plugin",
		"glassClock", "lunarCalendar", "moonPhase", "vinylRecord", "weatherForecast",
		"polaroidMemories", "aiAgentBoard", "flipClock", "declarative":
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
	case "quickToggle":
		return "1x1"
	case "clock", "calendar", "photoFrame", "analogClock", "activityRings", "appFolder", "volumeSlider", "squareClock", "moonPhase":
		return "small"
	case "lunarCalendar", "weatherForecast":
		return "large"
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
func (a *App) widgetsPage(x, y, w float32) float32 {
	return a.appleWidgetsGallery(x, y, w)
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
	case "1x1":
		return [2]float64{76, 76}
	case "2x1":
		return [2]float64{164, 76}
	case "1x2":
		return [2]float64{76, 164}
	case "2x3":
		return [2]float64{164, 252}
	case "4x1":
		return [2]float64{340, 76}
	case "small", "2x2":
		return [2]float64{164, 164}
	case "large", "4x4":
		return [2]float64{340, 340}
	case "xlarge", "4x8":
		return [2]float64{692, 340}
	}
	if cols, rows, ok := parseWidgetGridSize(size); ok {
		return [2]float64{float64(cols*88 - 12), float64(rows*88 - 12)}
	}
	return [2]float64{340, 164}
}

func parseWidgetGridSize(size string) (int, int, bool) {
	parts := strings.Split(strings.ToLower(strings.TrimSpace(size)), "x")
	if len(parts) != 2 {
		return 0, 0, false
	}
	var c, r int
	if _, err := fmt.Sscanf(parts[0], "%d", &c); err != nil || c < 1 || c > 8 {
		return 0, 0, false
	}
	if _, err := fmt.Sscanf(parts[1], "%d", &r); err != nil || r < 1 || r > 8 {
		return 0, 0, false
	}
	return c, r, true
}

// widgetSizeGrid 是尺寸规格卡上的半格跨度标签（CELL=76, GAP=12）。
func widgetSizeGrid(size string) string {
	switch size {
	case "small":
		return "2×2"
	case "medium":
		return "4×2"
	case "large":
		return "4×4"
	case "xlarge", "4x8":
		return "4×8"
	}
	if cols, rows, ok := parseWidgetGridSize(size); ok {
		return fmt.Sprintf("%d×%d", cols, rows)
	}
	return "4×2"
}

// widgetLibraryPanel groups discovery, display preferences and placement.
func (a *App) widgetLibraryPanel(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	t := theme60(p)
	const panelH float32 = 284
	card60(&t, x, y, w, panelH, 0)
	heading60("桌面组件库", x+24, y+16, 20, t.text, w-312)
	rule60(&t, x+24, y+94, w-48)
	rule60(&t, x+24, y+222, w-48)
	// 真实搜索：中文名称与 kind 键都参与匹配；字段固定在卡片右缘内，窄宽度时收缩。
	searchW := widgetLibrarySearchWidth(w)
	searchX := x + w - 24 - searchW
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(searchX), mygostyle.Top(y+16), mygostyle.Width(searchW), mygostyle.Height(34), mygostyle.Radius(8), mygostyle.BorderWidth(1), mygostyle.BorderColor(Col(t.border)), mygostyle.Background(Col(t.inset))).IgnoreInput(true)
	icon60("search", searchX+10, y+24, 18, t.secondary).IgnoreInput(true)
	libState := a.widgetLibraryState()
	querySig := ui.NewSignal(libState.query)
	ui.Effect(func() {
		if v := querySig.Get(); v != libState.query {
			libState.query = v
			a.Refresh()
		}
	})
	ui.TextInputBase(querySig).
		Placeholder("搜索时钟、天气、网速等组件…").Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(searchX+36), mygostyle.Top(y+24), mygostyle.Width(searchW-48), mygostyle.Height(18), mygostyle.FixedLineHeight(18), mygostyle.Font(UIFont), mygostyle.FontSize(12), mygostyle.TextColor(Col(s.OnSurface)), mygostyle.Background(mygostyle.Transparent), mygostyle.BorderWidth(0), mygostyle.BorderColor(mygostyle.Transparent)).Label("搜索组件").
		FocusRing(false)

	categories := []struct {
		key, label string
		width      float32
	}{
		{"全部", fmt.Sprintf("全部 (%d)", len(widgetKindLabels)), 108},
		{"效率与日程", "效率与日程", 126},
		{"音乐与桌搭", "音乐与桌搭", 126},
		{"硬件与性能", "硬件与性能", 126},
	}
	catScale := widgetLibraryCategoryScale(w)
	cx := x + 24
	for _, cat := range categories {
		cat := cat
		chipW := cat.width * catScale
		tabItem60(&t, "wl-cat-"+cat.key, "wl-cat-"+cat.key, cat.label, cx, y+58, chipW, 36,
			a.widgetLibraryCategory() == cat.key, func() {
				a.setWidgetLibraryValue("_category", cat.key)
				a.cancelPendingWidgetPreviews()
			})
		cx += chipW + 8
	}

	// Resolve the explicit selection against what is visible after the category
	// and query filters; an empty result clears it so Add cannot add a hidden kind.
	entries := a.widgetLibraryEntries()
	selectedKind, hasSelection := a.widgetLibrarySelectedKind(entries)
	selectedLabel := "未选择组件"
	if hasSelection {
		selectedLabel = "已选：" + widgetKindLabel(selectedKind)
	}

	colGap := float32(26)
	leftW := desktop.Grid{Width: w, Left: 24, Right: 24, Gap: colGap, Columns: 2}.Resolve().Width
	rightX := x + 24 + leftW + colGap
	rightW := w - 24 - (rightX - x)

	Label("组件尺寸", x+24, y+106, 12, s.OnSurface, true, leftW)
	count := widgetSizeOptions(selectedKind)
	cardW := desktop.Grid{Width: leftW, Gap: 10, Columns: uint32(count)}.Resolve().Width
	for i, sz := range widgetSizes[:count] {
		sz := sz
		bx := x + 24 + float32(i)*(cardW+10)
		by := y + 128
		selected := resolvedWidgetSize(selectedKind, a.widgetLibrarySize()) == sz.key
		card := ui.ButtonBase().Key("wl-size-"+sz.key).Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(bx), mygostyle.Top(by), mygostyle.Width(cardW), mygostyle.Height(80), mygostyle.Radius(12), mygostyle.Background(Col(s.High)), mygostyle.Cursor(mygostyle.CursorPointer)).Label(sz.label + " " + widgetSizeGrid(sz.key))
		card.AccessSelected(selected)
		if selected {
			card.Style(mygostyle.BorderWidth(1.5), mygostyle.BorderColor(Col(t.text)))
		} else {
			card.Style(mygostyle.BorderWidth(1), mygostyle.BorderColor(AlphaCol(s.OnSurface, 0.07)))
		}
		card.OnClick(wrapClick(func() {
			a.setWidgetLibraryValue("_defaultSize", sz.key)
			a.setWidgetLibraryValue("_sizeOverride", "1")
			a.cancelPendingWidgetPreviews()
		}))
		card.Children(func() {
			pw, ph := float32(34), float32(34)
			if sz.key == "medium" {
				pw, ph = 62, 30
			} else if sz.key == "large" {
				pw, ph = 44, 44
			}
			ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left((cardW-pw)/2), mygostyle.Top(12), mygostyle.Width(pw), mygostyle.Height(ph), mygostyle.Radius(7), mygostyle.Background(Col(s.Container)), mygostyle.BorderWidth(1), mygostyle.BorderColor(AlphaCol(s.Primary, 0.35))).IgnoreInput(true)
			CenteredText(sz.label+" "+widgetSizeGrid(sz.key), 0, 54, cardW, 20, 10.5,
				boolColor(selected, s.Primary, s.OnSurfaceVariant), selected).IgnoreInput(true)
		})
	}

	opacity := a.widgetLibraryOpacity()
	Label(fmt.Sprintf("材质与透明度 (%d%%)", int(math.Round(opacity*100))), rightX, y+106, 12, s.OnSurface, true, rightW)
	materialNames := make([]string, len(widgetMaterials))
	materialIndex := 0
	for i, mat := range widgetMaterials {
		materialNames[i] = mat.label
		if a.widgetLibraryMaterial() == mat.key {
			materialIndex = i
		}
	}
	segmented60(&t, materialNames, rightX, y+128, rightW, 34, materialIndex, func(i int) {
		a.setWidgetLibraryValue("_material", widgetMaterials[i].key)
		a.cancelPendingWidgetPreviews()
	})
	// The Slider works in 0..1 fractions; the committed 5..100% value and this
	// callback are exact inverse mappings so the thumb does not move next frame.
	Slider(p, "WidgetLibraryOpacity", rightX, y+172, rightW-48, 26,
		widgetLibraryOpacityFraction(opacity), true, func(fraction float64) {
			a.setWidgetLibraryValue("_opacity", fmt.Sprintf("%.2f", widgetLibraryOpacityValue(fraction)))
			a.cancelPendingWidgetPreviews()
			a.Refresh()
		})
	Label(fmt.Sprintf("%d%%", int(math.Round(opacity*100))), rightX+rightW-40, y+176, 11, s.OnSurfaceVariant, true, 36)

	label60(selectedLabel, x+24, y+panelH-49, 14, t.text, 500, w-210)
	label60("拖动松开后自动对齐，右键可整理当前屏幕", x+24, y+panelH-26, 11, t.secondary, 400, w-210)
	Button(p, "wl-add", x+w-24-132, y+panelH-48, 132, 34, "+ 添加到桌面", "", false,
		a.widgetLibraryCanAdd(hasSelection), func() {
			kind, ok := a.widgetLibrarySelectedKind(a.widgetLibraryEntries())
			if !ok {
				return
			}
			a.command("widgetAdd", a.widgetAddPayload(kind, resolvedWidgetSize(kind, a.widgetLibrarySize())))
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

func (a *App) widgetMaterialShowcase(p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	heading60("五档光学材质对比", x, y, 16, t.text, 168)
	rightLabel60("流光折射、莫奈取色、动态彩卡与经典哑光，点击一键切换", x+176, y+3, w-176, 12, t.secondary, false)
	top := y + 26
	// 统一 5 列干净中性竖卡（上图下文居中），在任意窗口宽度下完整展示绝不截断，且彻底告别糖果色块
	cols := 5
	gap := float32(10)
	cardW := (w - gap*float32(cols-1)) / float32(cols)
	if cardW < 96 {
		cols = 3
		cardW = (w - gap*float32(cols-1)) / float32(cols)
	}
	cardH := float32(124)
	cardBg := Col(t.surface)
	cardLine := AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)
	mats := []string{"liquidGlass", "monetFrost", "colorCard", "solidDark", "solidLight"}
	for i, mat := range mats {
		mat := mat
		col := i % cols
		row := i / cols
		bx := x + float32(col)*(cardW+gap)
		by := top + float32(row)*(cardH+gap)
		on := a.widgetLibraryMaterial() == mat
		btn := ui.ButtonBase().Key("wl-showcase-"+mat).Style(
			mygostyle.Position(mygostyle.Absolute), mygostyle.Left(bx), mygostyle.Top(by),
			mygostyle.Width(cardW), mygostyle.Height(cardH), mygostyle.Radius(themes.RadiusCard60),
			mygostyle.Background(cardBg), mygostyle.Cursor(mygostyle.CursorPointer),
			mygostyle.Hover(mygostyle.Background(Col(t.inset))),
		).Label("切换材质 " + widgetMaterialLabel(mat))
		btn.AccessSelected(on)
		if on {
			btn.Style(mygostyle.BorderWidth(1.5), mygostyle.BorderColor(Col(t.blue)))
		} else {
			btn.Style(mygostyle.BorderWidth(1), mygostyle.BorderColor(cardLine))
		}
		btn.OnClick(wrapClick(func() {
			a.setWidgetLibraryValue("_material", mat)
			a.cancelPendingWidgetPreviews()
		}))
		btn.Children(func() {
			previewSz := float32(70)
			if cardW < 112 {
				previewSz = 58
			}
			px := (cardW - previewSz) * 0.5
			if a.Win != nil {
				a.widgetPreviewWithMaterial("clock", "small", mat, px, 10, previewSz, previewSz)
			}
			CenteredText(widgetMaterialLabel(mat), 6, 86, cardW-12, 18, 12.5, t.text, true).IgnoreInput(true)
			CenteredText(widgetMaterialEnglish(mat), 6, 106, cardW-12, 16, 10, t.secondary, false).IgnoreInput(true)
			if on {
				ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(cardW-22), mygostyle.Top(7), mygostyle.Width(15), mygostyle.Height(15), mygostyle.Radius(8), mygostyle.Background(Col(t.blue))).IgnoreInput(true)
				CenteredText("✓", cardW-22, 7, 15, 15, 9.5, t.onBlue, true).IgnoreInput(true)
			}
		})
	}
	rows := (len(mats) + cols - 1) / cols
	return top + float32(rows)*cardH + float32(rows-1)*gap
}

// widgetGlassSettings 读取当前全局光学玻璃与外观布局设置（带规范化默认值）。
func (a *App) widgetGlassSettings() map[string]any {
	out := map[string]any{
		"backdropMode":     "wallpaper",
		"refraction":       0.65,
		"dispersion":       0.35,
		"blur":             0.55,
		"saturation":       1.35,
		"specularAngle":    135.0,
		"borderEnabled":    true,
		"tintStrength":     0.32,
		"pauseOnOccluded":  true,
		"liveCaptureFps":   30.0,
		"cornerPreset":     "medium",
		"widgetTheme":      "default",
		"marginLeft":       16.0,
		"marginTop":        16.0,
		"marginRight":      16.0,
		"marginBottom":     16.0,
		"customFontFamily": "",
	}
	raw, _ := a.settings()["DesktopWidgetGlass"].(map[string]any)
	if raw == nil {
		return out
	}
	if mode, ok := raw["backdropMode"].(string); ok && (mode == "wallpaper" || mode == "live") {
		out["backdropMode"] = mode
	}
	if cp, ok := raw["cornerPreset"].(string); ok && (cp == "small" || cp == "medium" || cp == "large") {
		out["cornerPreset"] = cp
	}
	if wt, ok := raw["widgetTheme"].(string); ok && (wt == "default" || wt == "macos") {
		out["widgetTheme"] = wt
	}
	if cf, ok := raw["customFontFamily"].(string); ok {
		out["customFontFamily"] = cf
	}
	for _, k := range []string{"refraction", "dispersion", "blur", "tintStrength"} {
		if v, ok := stateFloat(raw, k); ok {
			out[k] = clamp01(v)
		}
	}
	for _, k := range []string{"marginLeft", "marginTop", "marginRight", "marginBottom"} {
		if v, ok := stateFloat(raw, k); ok {
			out[k] = math.Max(0, math.Min(160, math.Round(v)))
		}
	}
	if v, ok := stateFloat(raw, "saturation"); ok {
		out["saturation"] = math.Max(0, math.Min(2, v))
	}
	if v, ok := stateFloat(raw, "specularAngle"); ok {
		out["specularAngle"] = math.Max(0, math.Min(360, v))
	}
	if v, ok := stateFloat(raw, "liveCaptureFps"); ok {
		out["liveCaptureFps"] = math.Max(15, math.Min(60, math.Round(v)))
	}
	if b, ok := raw["borderEnabled"].(bool); ok {
		out["borderEnabled"] = b
	}
	if b, ok := raw["pauseOnOccluded"].(bool); ok {
		out["pauseOnOccluded"] = b
	}
	return out
}

func (a *App) updateWidgetGlass(patch map[string]any) {
	next := a.widgetGlassSettings()
	for k, v := range patch {
		next[k] = v
	}
	if a.State == nil {
		a.State = map[string]any{}
	}
	settings, ok := a.State["settings"].(map[string]any)
	if !ok || settings == nil {
		settings = map[string]any{}
		a.State["settings"] = settings
	}
	settings["DesktopWidgetGlass"] = next
	a.cancelPendingWidgetPreviews()
	a.pushNative("DesktopWidgetGlass", next)
	a.Refresh()
}

// widgetGlassConfigPanel 渲染光学玻璃折射/色散/模糊/饱和度/高光与双模背景采样设置面板（默认折叠为单行精密摘要条，减少页面冗余）。
func (a *App) widgetGlassConfigPanel(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	t := theme60(p)
	cfg := a.widgetGlassSettings()
	mode, _ := cfg["backdropMode"].(string)
	isLive := mode == "live"

	if !a.widgetGlassExpanded {
		const barH float32 = 50
		card60(&t, x, y, w, barH, themes.RadiusCard60)
		modeText := "壁纸直读"
		if isLive {
			modeText = "实时背后窗口"
		}
		cpText := "中圆角"
		if cp, _ := cfg["cornerPreset"].(string); cp == "small" {
			cpText = "小圆角"
		} else if cp == "large" {
			cpText = "大圆角"
		}
		themeText := "点屿原生"
		if wt, _ := cfg["widgetTheme"].(string); wt == "macos" {
			themeText = "macOS 主题"
		}
		refr, _ := stateFloat(cfg, "refraction")
		heading60("光学玻璃、圆角与桌面网格", x+18, y+15, 14, t.text, 210)
		summary := fmt.Sprintf("%s  ·  %s  ·  %s  ·  折射 %d%%", themeText, modeText, cpText, int(math.Round(refr*100)))
		label60(summary, x+210, y+17, 12, t.secondary, 400, max(120, w-360)).Style(mygostyle.Overflow(mygostyle.Clip))
		Button60(&t, "wg-expand", x+w-108, y+11, 90, 28, "展开精调", "", 1, true, func() {
			a.widgetGlassExpanded = true
			a.Refresh()
		})
		return y + barH
	}

	panelH := float32(458)
	if isLive {
		panelH = 510
	}
	card60(&t, x, y, w, panelH, themes.RadiusCard60)
	heading60("光学玻璃、圆角与桌面网格", x+24, y+16, 15, t.text, w-256)
	Button60(&t, "wg-collapse", x+w-24-184, y+13, 82, 28, "收起面板", "", 2, true, func() {
		a.widgetGlassExpanded = false
		a.Refresh()
	})
	Button(p, "wg-reset", x+w-24-92, y+13, 92, 28, "恢复默认", "", true, true, func() {
		a.updateWidgetGlass(map[string]any{
			"backdropMode":     "wallpaper",
			"refraction":       0.65,
			"dispersion":       0.35,
			"blur":             0.55,
			"saturation":       1.35,
			"specularAngle":    135.0,
			"borderEnabled":    true,
			"tintStrength":     0.32,
			"pauseOnOccluded":  true,
			"liveCaptureFps":   30.0,
			"cornerPreset":     "medium",
			"widgetTheme":      "default",
			"marginLeft":       16.0,
			"marginTop":        16.0,
			"marginRight":      16.0,
			"marginBottom":     16.0,
			"customFontFamily": "",
		})
	})

	// 桌面小组件视觉主题切换（点屿原生 / macOS 主题）
	wtKey, _ := cfg["widgetTheme"].(string)
	wtIdx := 0
	if wtKey == "macos" {
		wtIdx = 1
	}
	Label("小组件主题", x+24, y+56, 12, s.OnSurface, true, 120)
	segmented60(&t, []string{"点屿原生", "macOS 主题"}, x+132, y+50, w-156, 32, wtIdx, func(i int) {
		wt := "default"
		if i == 1 {
			wt = "macos"
		}
		a.updateWidgetGlass(map[string]any{"widgetTheme": wt})
	})

	// 双模背景采样分段切换
	modeIdx := 0
	if isLive {
		modeIdx = 1
	}
	Label("背景采样模式", x+24, y+98, 12, s.OnSurface, true, 120)
	segmented60(&t, []string{"壁纸直读（节能莫奈）", "实时映出背后窗口"}, x+132, y+92, w-156, 32, modeIdx, func(i int) {
		m := "wallpaper"
		if i == 1 {
			m = "live"
		}
		a.updateWidgetGlass(map[string]any{"backdropMode": m})
	})

	// 两个开关：全屏/最大化遮挡自动休眠 + 玻璃描边
	colGap := float32(24)
	halfW := desktop.Grid{Width: w, Left: 24, Right: 24, Gap: colGap, Columns: 2}.Resolve().Width
	rightX := x + 24 + halfW + colGap

	pauseOnOccluded, _ := cfg["pauseOnOccluded"].(bool)
	Label("全屏/最大化遮挡自动休眠", x+24, y+140, 12, s.OnSurface, true, halfW-64)
	Switch(p, "wg-pause-occluded", x+24+halfW-52, y+136, pauseOnOccluded, func() {
		a.updateWidgetGlass(map[string]any{"pauseOnOccluded": !pauseOnOccluded})
	})

	borderEnabled, _ := cfg["borderEnabled"].(bool)
	Label("玻璃菲涅尔高光描边", rightX, y+140, 12, s.OnSurface, true, halfW-64)
	Switch(p, "wg-border-enabled", rightX+halfW-52, y+136, borderEnabled, func() {
		a.updateWidgetGlass(map[string]any{"borderEnabled": !borderEnabled})
	})

	rule60(&t, x+24, y+174, w-48)

	// 6 项光学精调滑块（2 列 × 3 行）
	type glassSlider struct {
		key, label, unit string
		min, max         float64
	}
	sliders := []glassSlider{
		{"refraction", "折射强度", "%", 0, 1},
		{"dispersion", "色散强度", "%", 0, 1},
		{"blur", "模糊程度", "%", 0, 1},
		{"saturation", "背景饱和度", "%", 0, 2},
		{"tintStrength", "玻璃染色强度", "%", 0, 1},
		{"specularAngle", "高光入射角", "°", 0, 360},
	}
	for i, item := range sliders {
		item := item
		col := i % 2
		row := i / 2
		sx := x + 24 + float32(col)*(halfW+colGap)
		sy := y + 186 + float32(row)*54
		cur, _ := stateFloat(cfg, item.key)
		frac := clamp01((cur - item.min) / (item.max - item.min))
		valLabel := fmt.Sprintf("%d%%", int(math.Round(cur*100)))
		if item.unit == "°" {
			valLabel = fmt.Sprintf("%d°", int(math.Round(cur)))
		}
		Label(item.label, sx, sy, 11.5, s.OnSurface, true, halfW-52)
		Label(valLabel, sx+halfW-44, sy, 11, s.OnSurfaceVariant, true, 44)
		Slider(p, "wg-slider-"+item.key, sx, sy+18, halfW, 24, frac, true, func(f float64) {
			v := item.min + clamp01(f)*(item.max-item.min)
			if item.unit == "°" {
				v = math.Round(v)
			} else {
				v = math.Round(v*100) / 100
			}
			a.updateWidgetGlass(map[string]any{item.key: v})
		})
	}

	// 三档圆角 + 四边独立安全边距
	rule60(&t, x+24, y+352, w-48)
	cpKey, _ := cfg["cornerPreset"].(string)
	cpIdx := 1
	if cpKey == "small" {
		cpIdx = 0
	} else if cpKey == "large" {
		cpIdx = 2
	}
	Label("全局圆角档位", x+24, y+368, 12, s.OnSurface, true, 100)
	segmented60(&t, []string{"小圆角 (20)", "中圆角 (28)", "大圆角 (38)"}, x+132, y+362, w-156, 32, cpIdx, func(i int) {
		presets := []string{"small", "medium", "large"}
		a.updateWidgetGlass(map[string]any{"cornerPreset": presets[i]})
	})

	// 四边独立边距快捷滑块（上 / 下 / 左 / 右）
	mColW := desktop.Grid{Width: w, Left: 24, Right: 24, Gap: 12, Columns: 4}.Resolve().Width
	margins := []struct{ key, label string }{
		{"marginLeft", "左边距"}, {"marginTop", "上边距"},
		{"marginRight", "右边距"}, {"marginBottom", "下边距"},
	}
	for i, m := range margins {
		m := m
		mx := x + 24 + float32(i)*(mColW+12)
		my := y + 404
		cur, _ := stateFloat(cfg, m.key)
		Label(fmt.Sprintf("%s %dpx", m.label, int(math.Round(cur))), mx, my, 11, s.OnSurfaceVariant, true, mColW)
		Slider(p, "wg-margin-"+m.key, mx, my+18, mColW, 22, clamp01(cur/160.0), true, func(f float64) {
			a.updateWidgetGlass(map[string]any{m.key: math.Round(clamp01(f) * 160.0)})
		})
	}

	if isLive {
		rule60(&t, x+24, y+452, w-48)
		fpsVal, _ := stateFloat(cfg, "liveCaptureFps")
		fpsOpts := []int{15, 30, 45, 60}
		fpsLabels := []string{"15 FPS", "30 FPS（均衡）", "45 FPS", "60 FPS"}
		fpsIdx := 1
		for i, v := range fpsOpts {
			if int(math.Round(fpsVal)) == v {
				fpsIdx = i
			}
		}
		Label("实时采样上限", x+24, y+470, 12, s.OnSurface, true, 120)
		segmented60(&t, fpsLabels, x+132, y+464, w-156, 32, fpsIdx, func(i int) {
			a.updateWidgetGlass(map[string]any{"liveCaptureFps": float64(fpsOpts[i])})
		})
	}

	return y + panelH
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

// widgetRows lists the desktop widgets with size chips, material chips and remove (gallery tail).
func (a *App) widgetRows(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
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
		cfgMap, _ := widget["config"].(map[string]any)
		cardColor := strings.TrimSpace(stateString(cfgMap, "", "cardColor"))
		rowH := float32(168)
		if curMat == "colorCard" {
			rowH = 212
		}
		Panel(p, x, y, w, rowH, s.Container)
		Label(fmt.Sprintf("%s %s · %s · %s", kindLabel(kind), kind, widgetSizeGrid(size), widgetMaterialLabel(curMat)),
			x+22, y+16, 15, s.OnSurface, true, w-300)
		Label(fmt.Sprintf("%s · 透明度 %d%% · 拖动调整位置", widgetDisplayLabel(displays, widget), int(math.Round(opacity*100))),
			x+22, y+42, 11, s.OnSurfaceVariant, false, w-300)
		if stackCounts[stackID] >= 2 {
			Chip(p, "wr-stack-"+id, x+w-346, y+12, 92, 26, "智能叠放 ("+itoa(stackCounts[stackID])+")", false, func() {
				a.command("widgetUpdate", map[string]any{"id": id, "stackId": "", "stackOrder": 0})
			})
		}
		IconButton(p, "编辑桌面组件 "+id, x+w-238, y+12, 40, 40, "edit", false, true, func() { a.openWidgetEditor(id) })
		IconButton(p, "移除桌面组件 "+id, x+w-196, y+12, 40, 40, "delete", false, true, func() {
			a.command("widgetRemove", map[string]any{"id": id})
		})
		Switch(p, "显示桌面组件 "+id, x+w-78, y+18, !hidden, func() {
			a.command("widgetUpdate", map[string]any{"id": id, "hidden": !hidden})
		})
		for i, sz := range widgetSizes[:widgetSizeOptions(kind)] {
			sz := sz
			Chip(p, "wr-"+id+sz.key, x+22+float32(i)*78, y+76, 72, 30, sz.label,
				size == sz.key, func() {
					a.command("widgetUpdate", map[string]any{"id": id, "size": sz.key})
				})
		}
		Label("材质", x+22, y+124, 11, s.OnSurfaceVariant, true, 40)
		matChipW := float32(88)
		if avail := (w - 94 - float32(len(widgetMaterials)-1)*8) / float32(len(widgetMaterials)); avail < matChipW {
			matChipW = max(64, avail)
		}
		for i, mat := range widgetMaterials {
			mat := mat
			Chip(p, "mat-"+id+mat.key, x+66+float32(i)*(matChipW+8), y+118, matChipW, 30, mat.label,
				curMat == mat.key, func() {
					a.command("widgetUpdate", map[string]any{"id": id, "material": mat.key})
				})
		}
		if curMat == "colorCard" {
			Label("彩卡色", x+22, y+168, 11, s.OnSurfaceVariant, true, 44)
			defRGB := widgetDefaultCardColorRGB(kind)
			curRGB := defRGB
			colorDesc := "自动语义色"
			if parsed, ok := parseHexColor(cardColor); ok {
				curRGB = parsed
				colorDesc = strings.ToUpper(cardColor)
			}
			ui.Box().Style(
				mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x+68), mygostyle.Top(y+164),
				mygostyle.Width(24), mygostyle.Height(24), mygostyle.Radius(7),
				mygostyle.Background(Col(curRGB)),
				mygostyle.BorderWidth(1), mygostyle.BorderColor(AlphaCol(s.OnSurface, 0.16)),
			).IgnoreInput(true)
			pickerKey := "widget-card-color-" + id
			widgetID := id
			widgetKind := kind
			pickBtn := Button(p, pickerKey, x+100, y+160, 128, 32, colorDesc, "", true, a.Connected, func() {
				a.openPickerCallback(pickerKey, kindLabel(widgetKind)+" · 彩卡颜色", curRGB, defRGB, func(hex string) {
					a.command("widgetUpdate", map[string]any{
						"id":          widgetID,
						"configPatch": map[string]any{"cardColor": hex},
					})
				}, func() {
					a.command("widgetUpdate", map[string]any{
						"id":          widgetID,
						"configPatch": map[string]any{"cardColor": ""},
					})
				})
			})
			a.anchorPicker(pickBtn, pickerKey)
			if cardColor != "" {
				Button(p, "wr-color-reset-"+id, x+236, y+160, 84, 32, "恢复自动", "", true, a.Connected, func() {
					a.command("widgetUpdate", map[string]any{
						"id":          widgetID,
						"configPatch": map[string]any{"cardColor": ""},
					})
				})
			}
		}
		y += rowH + 12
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
