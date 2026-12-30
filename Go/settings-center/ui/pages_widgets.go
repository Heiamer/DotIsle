// The widgets page (desktop_cards.rs gallery): per-kind size chips and style cards
// that add widgets through the island, plus the list of desktop widgets. Preview
// interiors render each kind's real content at its 1:1 desktop size (desktop_cards.rs
// card + widget_extras.rs render), scaled down by the card container exactly like
// the Rust gallery append transform. Original uses the live palette; the four other
// styles use fixed schemes approximating the Rust theme modules.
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
	mygostyle "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// widgetLibraryEntry is one searchable library kind. Labels are Chinese display
// names; kind is the serde camelCase value used in the widgetAdd payload.
type widgetLibraryEntry struct{ kind, label string }

// widgetLibraryState holds page-local search and selection state. It lives outside
// App.State because TextInput needs a stable string pointer across state packets.
type widgetLibraryState struct {
	query                    string
	selected                 string
	cardColors               map[string]string
	previews                 map[widgetPreviewKey]widgetPreviewResult
	pending                  bool
	previewGen               uint64
	previewRev               *ui.Signal[uint64]
	slotSigs                 map[string]*ui.Signal[uint64]
	sched                    *widgetPreviewScheduler
	expandedStackWidgetID    string
	confirmRemoveStackWidget string
}

func (s *widgetLibraryState) previewSig() *ui.Signal[uint64] {
	if s.previewRev == nil {
		s.previewRev = ui.NewSignal(uint64(0))
	}
	return s.previewRev
}

func (s *widgetLibraryState) bumpPreview() {
	if s.previewRev != nil {
		s.previewRev.Set(s.previewRev.Peek() + 1)
	}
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

var widgetStyleLabels = [5]string{"默认", "Miuix", "终端", "像素", "画廊"}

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

// widgetStyleCard draws one style card: live widget preview, style label, add button.
func (a *App) widgetStyleCard(p *Palette, x, y, cw float32, kind, size string, style int) {
	s := &p.Scheme
	Panel(p, x, y, cw, 250, s.Container)
	dims := widgetDims(size)
	pw, ph := dims[0], dims[1]
	scale := float64(cw-32) / pw
	if 150/ph < scale {
		scale = 150 / ph
	}
	a.widgetPreview(p, kind, size, style,
		x+(cw-float32(pw*scale))/2, y+12, float32(pw*scale), float32(ph*scale))
	Label(widgetStyleLabels[style], x+18, y+172, 15, s.OnSurface, true, cw-36)
	styleKey := widgetStyleKeys[style]
	Button(p, "add-"+kind+styleKey, x+16, y+206, cw-32, 32, "添加到桌面", "add", false,
		a.widgetCount() < 48, func() {
			a.command("widgetAdd", map[string]any{
				"kind": kind, "size": size, "style": styleKey})
		})
}

var widgetStyleKeys = [5]string{"original", "miuix", "terminal", "pixel", "gallery"}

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
func (a *App) widgetPreview(p *Palette, kind, size string, styleIndex int, x, y, w, h float32) {
	a.appleDesktopPreview(p, kind, size, x, y, w, h)
}

// widgetCardBody ports desktop_cards.rs fn card for the six native cards.
func (a *App) widgetCardBody(ws *widgetScheme, kind, size string, ix, iy, iw, ih float32) {
	s := &ws.colors
	bg := s.Container
	if kind == "focus" {
		bg = s.TertiaryContainer
	} else if kind == "music" {
		bg = s.PrimaryContainer
	}
	wPanel(ws, ix, iy, iw, ih, bg)
	x, y := ix+16, iy+16
	w := iw - 32
	big := size == "large"
	small := size == "small"
	wLabel(ws, kindLabel(kind), x, y, 12, s.OnSurfaceVariant, true, w)
	switch kind {
	case "clock":
		a.widgetClock(ws, x, y, w, ix, iy, iw, big, small)
	case "calendar":
		a.widgetCalendar(ws, x, y+22, w, ih-54, big)
	case "todos":
		a.widgetTodos(ws, x, y, w, ix, iy, ih, big, small)
	case "focus":
		a.widgetFocus(ws, x, y, w, ix, iy, iw, ih, big, small)
	case "music":
		a.widgetMusic(ws, x, y, w, ix, iy, iw, ih, big, small)
	case "system":
		a.widgetSystem(ws, x, y, w, ix, iy, ih, big, small)
	}
}

// widgetClock renders Kind::Clock: the large time, the date line and, on the
// large size, the analog face at 239 below the panel top (desktop_cards.rs).
func (a *App) widgetClock(ws *widgetScheme, x, y, w, ix, iy, iw float32, big, small bool) {
	s := &ws.colors
	now := time.Now()
	hour, minute := now.Hour(), now.Minute()
	wLabel(ws, twoDigits(hour)+":"+twoDigits(minute), x, y+31,
		boolSize(small, 34, 48), s.OnSurface, true, w)
	month, day := int(now.Month()), now.Day()
	wLabel(ws, itoa(month)+"月"+itoa(day)+"日 · "+widgetWeekdayLabel(now.Year(), month, day),
		x, y+boolSize(small, 88, 102), 11, s.OnSurfaceVariant, false, w)
	if !big {
		return
	}
	cx := ix + iw/2
	cy := iy + 239
	// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(cx-66), mygostyle.Top(cy-66), mygostyle.Width(132), mygostyle.Height(132), mygostyle.Radius(66), mygostyle.Background(Col(s.High)))
	for i := 0; i < 12; i++ {
		deg := float64(i) * 30
		rad := deg * math.Pi / 180
		// TODO(mygo 1.0): .Left(cx + float32(math.Sin(rad)*59) - 1) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(cy - float32(math.Cos(rad)*59) - 3) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(s.OnSurfaceVariant)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(cx+float32(math.Sin(rad)*59)-1), mygostyle.Top(cy-float32(math.Cos(rad)*59)-3), mygostyle.Width(2), mygostyle.Height(6), mygostyle.Radius(1), mygostyle.Background(Col(s.OnSurfaceVariant)), mygostyle.Origin(0.5, 0.5), mygostyle.Rotate(float32(deg)))
	}
	// Hour and minute hands, rotated bars pinned at the face center.
	wHand(cx, cy, 34, 4, float64(hour%12)*30+float64(minute)*0.5, s.OnSurface)
	wHand(cx, cy, 49, 3, float64(minute)*6, s.Primary)
	// TODO(mygo 1.0): .Background(Col(s.Primary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(cx-4), mygostyle.Top(cy-4), mygostyle.Width(8), mygostyle.Height(8), mygostyle.Radius(4), mygostyle.Background(Col(s.Primary)))
}

// wHand draws one clock hand: a bar standing on the face center, rotated clockwise.
func wHand(cx, cy, length, width float32, degrees float64, rgb uint32) {
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(cx-width/2), mygostyle.Top(cy-length), mygostyle.Width(width), mygostyle.Height(length), mygostyle.Radius(width/2), mygostyle.Background(Col(rgb)), mygostyle.Origin(0.5, 1), mygostyle.Rotate(float32(degrees)))
}

// widgetCalendar renders Kind::Calendar: month header and the day grid with a
// filled pill on today (desktop_cards.rs).
func (a *App) widgetCalendar(ws *widgetScheme, x, y, w, h float32, big bool) {
	drawWidgetCalendar(ws, x, y, w, h, time.Now(), big)
}

func drawWidgetCalendar(ws *widgetScheme, x, y, w, h float32, now time.Time, big bool) {
	s := &ws.colors
	year, month, day := now.Year(), int(now.Month()), now.Day()
	wLabel(ws, itoa(year)+" 年 "+itoa(month)+" 月", x, y,
		boolSize(big, 22, 18), s.Primary, true, w)
	cw := w / 7
	top := y + boolSize(big, 45, 32)
	headerH := boolSize(big, 24, 14)
	first, days := widgetFirstWeekday(year, month), widgetDaysInMonth(year, month)
	rows := (first + days + 6) / 7
	ch := (y + h - top - headerH) / float32(rows)
	for i, head := range [7]string{"一", "二", "三", "四", "五", "六", "日"} {
		wCenter(ws, head, x+float32(i)*cw, top, cw, headerH, boolSize(big, 12, 10), s.OnSurfaceVariant, false)
	}
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for d := 1; d <= days; d++ {
		n := first + d - 1
		cellX := x + float32(n%7)*cw
		cellY := top + headerH + float32(n/7)*ch
		today := d == day
		if today {
			// TODO(mygo 1.0): .Left(cellX + 1) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(cellY) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Height(ch) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Radius(ch / 2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Radius(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(s.Primary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(cellX+1), mygostyle.Top(cellY), mygostyle.Width(cw-2), mygostyle.Height(ch), mygostyle.Radius(ch/2), mygostyle.Background(Col(s.Primary)))
		}
		ink, bold := s.OnSurface, false
		if today {
			ink, bold = s.OnPrimary, true
		}
		wCenter(ws, itoa(d), cellX, cellY, cw, ch, boolSize(big, 15, 10), ink, bold)
	}
}

// widgetTodos renders Kind::Todos: the pending count, the next rows and the add
// button (desktop_cards.rs; live todo items, "清爽的一天" when empty).
func (a *App) widgetTodos(ws *widgetScheme, x, y, w, ix, iy, ih float32, big, small bool) {
	s := &ws.colors
	now, _ := a.todoNow()
	items := []goTodo{}
	for _, t := range a.todoItems() {
		if !todoDone(t, now) {
			items = append(items, t)
		}
	}
	slices.SortFunc(items, func(a, b goTodo) int {
		if c := cmp.Compare(a.Date, b.Date); c != 0 {
			return c
		}
		return cmp.Compare(a.Time, b.Time)
	})
	wLabel(ws, itoa(len(items))+" 件小事", x, y+24,
		boolSize(small, 22, 27), s.OnSurface, true, w)
	if len(items) == 0 {
		wLabel(ws, "清爽的一天", x, y+71, 14, s.OnSurfaceVariant, false, w)
	}
	rows := 1
	if big {
		rows = 4
	}
	for i := 0; i < len(items) && i < rows; i++ {
		ty := y + 67 + float32(i)*50
		Icon("check", x-2, ty+6, 24, s.OnSurfaceVariant)
		wLabel(ws, items[i].Title, x+33, ty+7, 13, s.OnSurface, true, w-37)
	}
	wButton(ws, x, iy+ih-44, w, 30, "添加待办", "add", true)
}

// widgetFocus renders Kind::Focus: the timer clock, optional subtitle, primary
// action button and the reset control (desktop_cards.rs).
func (a *App) widgetFocus(ws *widgetScheme, x, y, w, ix, iy, iw, ih float32, big, small bool) {
	s := &ws.colors
	timer := a.currentTimer()
	clock := "25:00"
	if timer != nil {
		clock = timerClock(timer)
	}
	wLabel(ws, clock, x, y+27, boolSize(small, 32, 43), s.OnSurface, true, w)
	if big {
		// Big cards carry the subtitle line between clock and button.
		subtitle := "25 分钟专注 · 5 分钟休息"
		if timer != nil {
			subtitle = timerSubtitle(timer)
		}
		wLabel(ws, subtitle, x, y+111, 13, s.OnSurfaceVariant, false, w)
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
	wButton(ws, x, iy+ih-53, bw, 38, label, icon, false)
	if !small {
		Icon("restart_alt", ix+iw-52+7, iy+ih-55+7, 24, s.OnSurfaceVariant)
	}
}

// widgetMusic renders Kind::Music: cover disc, track line, transport and — on the
// large size — the current lyric line and the progress bar (desktop_cards.rs).
func (a *App) widgetMusic(ws *widgetScheme, x, y, w, ix, iy, iw, ih float32, big, small bool) {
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
	// TODO(mygo 1.0): .Background(Col(recordBg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x), mygostyle.Top(y+27), mygostyle.Width(cover), mygostyle.Height(cover), mygostyle.Radius(radius), mygostyle.Background(Col(recordBg)))
	glyph := cover * 0.32
	Icon("music_note", x+(cover-glyph)/2, y+27+(cover-glyph)/2, glyph, s.OnSurfaceVariant)
	tx, ty, tw := x, y+73, w
	if !small {
		tx, ty, tw = x+cover+12, y+30, w-cover-12
	}
	wLabel(ws, a.trackTitle(), tx, ty, boolSize(small, 13, 17), s.OnPrimaryContainer, true, tw)
	if !small {
		wLabel(ws, a.trackArtist(), tx, ty+30, 12, s.OnPrimaryContainer, false, tw)
	}
	if big {
		line := stateString(a.lyricFrame(), "", "currentLine")
		if line == "" {
			line = "把耳朵交给音乐，把此刻留给自己。"
		}
		wLabel(ws, line, x, y+125, 16, s.OnPrimaryContainer, false, w)
		fraction, duration := a.mediaFraction()
		a.widgetProgress(ws, x, y+185, w, 24, fraction, fraction*duration, duration)
	}
	// Transport: prev / play-pause (filled accent) / next, centered on the card.
	by := iy + ih - 49
	bw, gap := float32(42), float32(18)
	if small {
		bw, gap = 36, 8
	}
	total := 3*bw + 2*gap
	bx := ix + iw/2 - total/2
	Icon("skip_previous", bx+(bw-22)/2, by+(bw-22)/2, 22, s.OnSurface)
	// TODO(mygo 1.0): .Left(bx + bw + gap) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(Col(s.Primary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(bx+bw+gap), mygostyle.Top(by), mygostyle.Width(bw), mygostyle.Height(bw), mygostyle.Radius(bw/2), mygostyle.Background(Col(s.Primary)))
	playIcon := "play_arrow"
	if a.playing() {
		playIcon = "pause"
	}
	Icon(playIcon, bx+bw+gap+(bw-24)/2, by+(bw-24)/2, 24, s.OnPrimary)
	Icon("skip_next", bx+2*(bw+gap)+(bw-22)/2, by+(bw-22)/2, 22, s.OnSurface)
}

// widgetProgress draws the static music progress line with its time labels
// (views.rs progress on the disabled slider look).
func (a *App) widgetProgress(ws *widgetScheme, x, y, w, h float32, fraction, pos, duration float64) {
	s := &ws.colors
	mid := y + h/2 - 2.5
	// TODO(mygo 1.0): .Background(AlphaCol(s.Outline, 0.4)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x), mygostyle.Top(mid), mygostyle.Width(float32(w)), mygostyle.Height(5), mygostyle.Radius(2.5), mygostyle.Background(AlphaCol(s.Outline, 0.4)))
	// TODO(mygo 1.0): .Background(AlphaCol(s.Primary, 0.4)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x), mygostyle.Top(mid), mygostyle.Width(w*float32(clamp01(fraction))), mygostyle.Height(5), mygostyle.Radius(2.5), mygostyle.Background(AlphaCol(s.Primary, 0.4)))
	wLabel(ws, widgetFormatTime(pos), x, y+h+2, 11, s.OnSurfaceVariant, false, 80)
	e := ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x+w-90), mygostyle.Top(y+h+2), mygostyle.Width(90), mygostyle.Justify(mygostyle.End))
	e.Children(func() {
		// TODO(mygo 1.0): .TextColor(Col(s.OnSurfaceVariant)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		line := ui.Text(widgetFormatTime(duration)).Style(mygostyle.FontSize(11), mygostyle.FixedLineHeight(LineHeight(11)), mygostyle.TextColor(Col(s.OnSurfaceVariant)), mygostyle.SingleLine(true))
		if ws.face != "" {
			line.Style(mygostyle.Font(ws.face))
		}
	})
}

// widgetSystem renders Kind::System: CPU / memory / battery rows with meter bars
// on the large size and the memory footnote (desktop_cards.rs).
func (a *App) widgetSystem(ws *widgetScheme, x, y, w, ix, iy, ih float32, big, small bool) {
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
		wLabel(ws, entry.title, x, ty, 12, s.OnSurfaceVariant, false, 65)
		text := "暂无读数"
		if entry.has {
			text = itoa(int(math.Round(entry.value))) + "%"
		}
		wLabel(ws, text, x+boolSize(small, 54, 82), ty,
			boolSize(big, 22, 15), s.OnSurface, true, w-60)
		if big {
			// TODO(mygo 1.0): .Top(ty + 36) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x), mygostyle.Top(ty+36), mygostyle.Width(w), mygostyle.Height(7), mygostyle.Radius(3), mygostyle.Background(Col(s.High)))
			// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			if entry.has {
				fw := float32(math.Max(math.Min(entry.value, 100), 0)) / 100 * w
				// TODO(mygo 1.0): .Top(ty + 36) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Width(fw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Background(Col(s.Primary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x), mygostyle.Top(ty+36), mygostyle.Width(fw), mygostyle.Height(7), mygostyle.Radius(3), mygostyle.Background(Col(s.Primary)))
			}
		}
	}
	if big {
		footer := "等待系统读数"
		if m.hasSizes {
			footer = fmt.Sprintf("内存 %.1f / %.1f GiB", m.usedGiB, m.totalGiB)
		}
		wLabel(ws, footer, x, iy+ih-43, 12, s.OnSurfaceVariant, false, w)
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

// widgetExtrasBody ports widget_extras.rs render for the nine information
// widgets: tinted rounded surface with a soft shadow, accent title and the
// Apple-style hierarchy of values.
func (a *App) widgetExtrasBody(ws *widgetScheme, kind, size string, ix, iy, iw, ih float32) {
	dark := ws.colors.Surface < 0x808080
	bg, fg, accent := extraColors(kind, dark)
	// TODO(mygo 1.0): .Background(Col(bg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(ix), mygostyle.Top(iy), mygostyle.Width(iw), mygostyle.Height(ih), mygostyle.Radius(24), mygostyle.Background(Col(bg)), mygostyle.Shadow(mygostyle.BoxShadow{X: 0, Y: 3, Blur: 7, Spread: 0, Color: mygostyle.RGBA(0, 0, 0, 0.09)}))
	x, y := ix+16, iy+16
	w := iw - 32
	baseline := y + 24
	bottom := iy + ih
	small := size == "small"
	large := size == "large"
	data := a.widgetPreviewData(kind)
	title := kindLabel(kind)
	switch kind {
	case "weather":
		title = wdataString(data, "city", "北京")
	case "worldClock":
		title = "UTC"
	}
	wLabel(ws, title, x, y, 14, accent, true, w)
	switch kind {
	case "note":
		text := []string{"记下一点想法", "点击编辑便签"}
		size := float32(16)
		if small {
			size = 14
		}
		rows := 4
		if large {
			rows = 10
		}
		for i, line := range text {
			if i >= rows {
				break
			}
			wLabel(ws, line, x, baseline+float32(i)*size*1.5, size, fg, false, w)
		}
	case "anniversary":
		wLabel(ws, "值得期待", x, baseline+8, boolSize(small, 22, 28), fg, true, w)
		wLabel(ws, "点击设置一个重要日期", x, baseline+66, 12, accent, false, w)
	case "weather":
		temperature := wdataFloat(data, "temperature", 18)
		code := int(wdataFloat(data, "code", 2))
		wLabel(ws, itoa(int(math.Round(temperature)))+"°", x, baseline+6,
			boolSize(small, 44, 52), fg, false, w)
		label := "天气更新中"
		switch {
		case code == 0:
			label = "晴"
		case code >= 1 && code <= 3:
			label = "多云"
		case code == 45 || code == 48:
			label = "有雾"
		case code >= 51 && code <= 67:
			label = "有雨"
		case code >= 71 && code <= 77:
			label = "有雪"
		case code >= 80 && code <= 86:
			label = "阵雨"
		case code >= 95 && code <= 99:
			label = "雷雨"
		}
		wLabel(ws, label, x, bottom-38, 12, fg, false, w)
		if large {
			high, hok := stateFloat(data, "high")
			low, lok := stateFloat(data, "low")
			if hok && lok {
				prefix := "最高 "
				if stateString(data, "", "dailyRangeKind") == "available-hourly-samples" {
					prefix = "预报范围 "
				}
				wLabel(ws, prefix+itoa(int(math.Round(high)))+"° / "+itoa(int(math.Round(low)))+"°", x, baseline+112, 14, fg, false, w)
			}
			wLabel(ws, stateString(data, "天气来源待更新", "source"), x, bottom-62, 10, accent, false, w)
		}
		if !small {
			name := "light_mode"
			if int(wdataFloat(data, "day", 1)) == 0 {
				name = "dark_mode"
			}
			Icon(name, ix+iw-77, baseline+7, 44, fg)
		}
	case "today":
		now := time.Now()
		wLabel(ws, itoa(int(now.Month()))+"月"+itoa(now.Day())+"日", x, baseline,
			boolSize(small, 24, 30), fg, true, w)
		wLabel(ws, itoa(a.pendingTodos())+" 件待办", x, baseline+52, 17, fg, true, w)
		wLabel(ws, itoa(a.runningTimers())+" 个计时进行中", x, baseline+82, 12, accent, false, w)
		if large {
			row := 0
			for _, t := range a.todoItems() {
				if t.Completed {
					continue
				}
				if row >= 4 {
					break
				}
				wLabel(ws, t.Title, x, baseline+132+float32(row)*30, 13, fg, false, w)
				row++
			}
		}
	case "battery":
		m := a.widgetSystemMetrics()
		text, status := "—", "未检测到电池"
		if m.hasBattery {
			text = itoa(int(m.battery)) + "%"
			if m.power {
				status = "已连接电源"
			} else {
				status = "正在使用电池"
			}
		}
		wLabel(ws, text, x, baseline, boolSize(small, 44, 52), fg, true, w)
		wMeter(x, bottom-52, w-4, 13, float32(m.battery/100), accent, mix(bg, accent, 0.18))
		wLabel(ws, status, x, bottom-31, 11, accent, false, w)
	case "storage":
		free := wdataFloat(data, "free", 128000000000)
		total := wdataFloat(data, "total", 512000000000)
		wLabel(ws, itoa(int(math.Round(free/1e9)))+" GB", x, baseline,
			boolSize(small, 30, 40), fg, true, w)
		wLabel(ws, "C: 可用空间", x, baseline+53, 12, accent, false, w)
		wMeter(x, bottom-39, w, 8, float32(1-free/math.Max(total, 1)), accent, mix(bg, accent, 0.16))
		if large {
			wLabel(ws, "总容量 "+itoa(int(math.Round(total/1e9)))+" GB",
				x, baseline+110, 15, fg, false, w)
		}
	case "worldClock":
		wLabel(ws, wdataString(data, "clock", "09:41"), x, baseline+4,
			boolSize(small, 36, 56), fg, true, w)
		wLabel(ws, wdataString(data, "date", "11月12日"), x, bottom-35, 12, accent, false, w)
		if large {
			name := "dark_mode"
			if hour := wdataFloat(data, "hour", 9); hour >= 6 && hour < 18 {
				name = "light_mode"
			}
			Icon(name, x, baseline+108, 52, accent)
		}
	case "launcher":
		wLabel(ws, "添加入口", x, baseline+8, boolSize(small, 20, 28), fg, true, w)
		wLabel(ws, "点击选择常用程序或网页", x, bottom-32, 11, accent, false, w)
	case "focusStats":
		todayMs, week := a.widgetFocusStats()
		wLabel(ws, itoa(int(todayMs/60000)), x, baseline, boolSize(small, 39, 48), fg, true, w)
		wLabel(ws, "分钟 · 今日专注", x, baseline+58, 11, accent, false, w)
		if large {
			max := 1.0
			for _, v := range week {
				if v > max {
					max = v
				}
			}
			cw := w / 7
			for i := 0; i < 7; i++ {
				amount := 0.0
				if i < len(week) {
					amount = week[i] / max
				}
				bh := float32(math.Max(amount*98, 3))
				// TODO(mygo 1.0): .Left(x + float32(i)*cw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Top(bottom - 51 - bh) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Width(cw - 8) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Height(bh) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Background(Col(accent)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x+float32(i)*cw), mygostyle.Top(bottom-51-bh), mygostyle.Width(cw-8), mygostyle.Height(bh), mygostyle.Radius(5), mygostyle.Background(Col(accent)))
			}
			wLabel(ws, "近七天 · 番茄专注与流程计时", x, bottom-32, 11, accent, false, w)
		}
	}
}

// extraColors ports widget_extras.rs colors(kind, dark): the per-kind background,
// foreground and accent of the information widgets.
func extraColors(kind string, dark bool) (uint32, uint32, uint32) {
	if dark {
		accent := uint32(0xA7BFFF)
		switch kind {
		case "note":
			accent = 0xF4D475
		case "battery":
			accent = 0x77DDA8
		case "weather":
			accent = 0x94C9FF
		}
		return 0x20232B, 0xF4F5F8, accent
	}
	switch kind {
	case "note":
		return 0xFFF1BC, 0x40331E, 0x9D7119
	case "anniversary":
		return 0xF1E9FC, 0x352C49, 0x8861BD
	case "weather":
		return 0x336CB3, 0xFFFFFF, 0xDAEBFF
	case "battery":
		return 0xEDF8F1, 0x193A2A, 0x268E58
	case "focusStats":
		return 0xF0EDFC, 0x362C50, 0x8964D3
	}
	return 0xFAFBFD, 0x262A33, 0x5786C9
}

// widgetPreviewData returns the island's live widgetData for the first desktop
// widget of this kind, so previews show real readings when one exists; each
// field falls back to the Rust demo fixture (widget_extras.rs verify).
func (a *App) widgetPreviewData(kind string) map[string]any {
	if a.State == nil {
		return nil
	}
	items, _ := a.State["desktopWidgets"].([]any)
	root, _ := a.State["widgetData"].(map[string]any)
	for _, item := range items {
		widget, ok := item.(map[string]any)
		if !ok || stateString(widget, "", "kind") != kind {
			continue
		}
		id, _ := widget["id"].(string)
		if d, ok := root[id].(map[string]any); ok {
			return d
		}
	}
	return nil
}

// widgetFocusStats reads a.State["widgetData"]["focusStats"] with the Rust demo
// fixture (75 minutes, one populated week) as fallback.
func (a *App) widgetFocusStats() (float64, []float64) {
	todayMs := 4500000.0
	week := []float64{1200000, 2400000, 1800000, 3600000, 2700000, 4200000, 4500000}
	if a.State == nil {
		return todayMs, week
	}
	root, _ := a.State["widgetData"].(map[string]any)
	stats, _ := root["focusStats"].(map[string]any)
	if stats == nil {
		return todayMs, week
	}
	if v, ok := stateFloat(stats, "todayMs"); ok {
		todayMs = v
	}
	if arr, ok := stats["week"].([]any); ok {
		parsed := []float64{}
		for _, v := range arr {
			if f, ok := v.(float64); ok {
				parsed = append(parsed, f)
			}
		}
		if len(parsed) > 0 {
			week = parsed
		}
	}
	return todayMs, week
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

// wdataFloat reads one numeric widget data field, falling back to the demo value.
func wdataFloat(data map[string]any, key string, demo float64) float64 {
	if v, ok := stateFloat(data, key); ok {
		return v
	}
	return demo
}

// wdataString reads one string widget data field, falling back to the demo value.
func wdataString(data map[string]any, key, demo string) string {
	if s := stateString(data, "", key); s != "" {
		return s
	}
	return demo
}

// widgetDaysInMonth ports dotisle_domain Date::days.
func widgetDaysInMonth(year, month int) int {
	switch month {
	case 4, 6, 9, 11:
		return 30
	case 2:
		if year%4 == 0 && (year%100 != 0 || year%400 == 0) {
			return 29
		}
		return 28
	}
	return 31
}

// widgetFirstWeekday ports Date::first_weekday: Gregorian calendar, Monday first.
func widgetFirstWeekday(year, month int) int {
	y := year - 1
	days := 365*y + y/4 - y/100 + y/400
	for m := 1; m < month; m++ {
		days += widgetDaysInMonth(year, m)
	}
	return days % 7
}

// widgetWeekdayLabel ports Date::weekday_label.
func widgetWeekdayLabel(year, month, day int) string {
	return [7]string{"星期一", "星期二", "星期三", "星期四", "星期五", "星期六", "星期日"}[(widgetFirstWeekday(year, month)+day-1)%7]
}

// widgetFormatTime formats seconds as m:ss (h:mm:ss past an hour), like the
// timers engine format_time.
func widgetFormatTime(seconds float64) string {
	s := int(math.Floor(seconds))
	if s < 0 {
		s = 0
	}
	h, m, sec := s/3600, (s/60)%60, s%60
	if h > 0 {
		return itoa(h) + ":" + twoDigits(m) + ":" + twoDigits(sec)
	}
	return itoa(m) + ":" + twoDigits(sec)
}

// boolSize picks one of two sizes (the Rust small/big branches).
func boolSize(flag bool, when, otherwise float32) float32 {
	if flag {
		return when
	}
	return otherwise
}

// wPanel draws the widget surface with the style's corner language and the
// on_surface hairline stroke (widgets.rs panel; Terminal skips the stroke).
func wPanel(ws *widgetScheme, x, y, w, h float32, rgb uint32) {
	// TODO(mygo 1.0): .Radius(ws.radius) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Radius(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	e := ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x), mygostyle.Top(y), mygostyle.Width(w), mygostyle.Height(h), mygostyle.Radius(ws.radius), mygostyle.Background(Col(rgb)))
	if !ws.terminal {
		alpha := 0.045
		if ws.colors.Surface < 0x808080 {
			alpha = 0.075
		}
		// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
		e.Style(mygostyle.BorderWidth(1), mygostyle.BorderColor(AlphaCol(ws.colors.OnSurface, alpha)))
	}
}

// wLabel draws one single-line preview label with the style's type treatment
// (widgets.rs label: the pixel size ramp and the Gallery serif display face).
func wLabel(ws *widgetScheme, text string, x, y, size float32, rgb uint32, bold bool, maxw float32) {
	size = rampSize(ws, size)
	face := ws.face
	if ws.serif != "" && size >= 20 {
		face = ws.serif
	}
	e := ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x), mygostyle.Top(y), mygostyle.Width(maxw))
	e.Children(func() {
		line := ui.Text(text).Style(mygostyle.FontSize(size), mygostyle.FixedLineHeight(LineHeight(size)), mygostyle.TextColor(Col(rgb)), mygostyle.SingleLine(true))
		if face != "" {
			line.Style(mygostyle.Font(face))
		}
		if bold {
			// TODO(mygo 1.0): .FontWeight is an attribute now: put s.FontWeight(…) in the element's Style, given a signal or a function of the state
			line.Style(mygostyle.FontWeight(600))
		}
	})
}

// wCenter centers one line in a rect, like the calendar cells (text line_fixed).
func wCenter(ws *widgetScheme, text string, x, y, w, h, size float32, rgb uint32, bold bool) {
	size = rampSize(ws, size)
	face := ws.face
	if ws.serif != "" && size >= 20 {
		face = ws.serif
	}
	e := ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x), mygostyle.Top(y), mygostyle.Width(w), mygostyle.Height(h), mygostyle.Justify(mygostyle.Center), mygostyle.Align(mygostyle.Center))
	e.Children(func() {
		line := ui.Text(text).Style(mygostyle.FontSize(size), mygostyle.FixedLineHeight(LineHeight(size)), mygostyle.TextColor(Col(rgb)), mygostyle.SingleLine(true))
		if face != "" {
			line.Style(mygostyle.Font(face))
		}
		if bold {
			// TODO(mygo 1.0): .FontWeight is an attribute now: put s.FontWeight(…) in the element's Style, given a signal or a function of the state
			line.Style(mygostyle.FontWeight(600))
		}
	})
}

// rampSize applies the pixel style's fixed label ramp (widgets.rs label pixel branch).
func rampSize(ws *widgetScheme, size float32) float32 {
	if !ws.pixel {
		return size
	}
	if size >= 28 {
		return 36
	}
	if size >= 20 {
		return 24
	}
	return 12
}

// wButton draws a static preview pill button (widgets.rs button look: filled
// primary or tonal container, 14px semibold label with an optional leading icon).
func wButton(ws *widgetScheme, x, y, w, h float32, text, icon string, tonal bool) {
	bg, fg := ws.colors.Primary, ws.colors.OnPrimary
	if tonal {
		bg, fg = ws.colors.SecondaryContainer, ws.colors.OnSecondaryContainer
	}
	// TODO(mygo 1.0): .Background(Col(bg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	e := ui.Row().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x), mygostyle.Top(y), mygostyle.Width(w), mygostyle.Height(h), mygostyle.Justify(mygostyle.Center), mygostyle.Align(mygostyle.Center), mygostyle.Gap(8), mygostyle.Radius(h/2), mygostyle.Background(Col(bg)))
	e.Children(func() {
		if icon != "" {
			// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			if svg := Symbol(icon); svg != nil {
				// TODO(mygo 1.0): .TextColor(Col(fg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Icon(svg).Style(mygostyle.FontSize(20), mygostyle.TextColor(Col(fg)))
			}
		}
		// TODO(mygo 1.0): .TextColor(Col(fg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		line := ui.Text(text).Style(mygostyle.Font(textFamily(text)), mygostyle.FontSize(14), mygostyle.FixedLineHeight(LineHeight(14)), mygostyle.TextColor(Col(fg)), mygostyle.FontWeight(600), mygostyle.SingleLine(true))
		if ws.face != "" {
			line.Style(mygostyle.Font(ws.face))
		}
	})
}

// wMeter draws the rounded progress meter (widget_extras.rs meter).
func wMeter(x, y, w, h, progress float32, accent, track uint32) {
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x), mygostyle.Top(y), mygostyle.Width(w), mygostyle.Height(h), mygostyle.Radius(h/2), mygostyle.Background(Col(track)))
	if progress > 0 {
		ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x), mygostyle.Top(y), mygostyle.Width(w*float32(clamp01(float64(progress)))), mygostyle.Height(h), mygostyle.Radius(h/2), mygostyle.Background(Col(accent)))
	}
}

// widgetRows lists the desktop widgets with size chips, material chips and remove (gallery tail).
func (a *App) widgetRows(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	libState := a.widgetLibraryState()
	raw, _ := a.State["desktopWidgets"].([]any)
	displays := displayChoices(a.State)
	type widgetRowMeta struct {
		id              string
		kind            string
		size            string
		stackID         string
		stackOrder      int
		stackAutoRotate bool
		locked          bool
		displayID       string
	}
	metas := make([]widgetRowMeta, 0, len(raw))
	stackCounts := map[string]int{}
	stackMembers := map[string][]widgetRowMeta{}
	for _, item := range raw {
		widget, ok := item.(map[string]any)
		if !ok {
			continue
		}
		id, _ := widget["id"].(string)
		kind := stateString(widget, "", "kind")
		size := resolvedWidgetSize(kind, stateString(widget, "medium", "size"))
		sid := stateString(widget, "", "stackId")
		order := 0
		if v, ok := stateFloat(widget, "stackOrder"); ok {
			order = int(math.Round(v))
		}
		autoRotate := true
		if v, ok := widget["stackAutoRotate"].(bool); ok {
			autoRotate = v
		}
		locked, _ := widget["locked"].(bool)
		dispID := ""
		if dp, ok := widget["displayPosition"].(map[string]any); ok {
			dispID = stateString(dp, "", "display")
		}
		meta := widgetRowMeta{
			id:              id,
			kind:            kind,
			size:            size,
			stackID:         sid,
			stackOrder:      order,
			stackAutoRotate: autoRotate,
			locked:          locked,
			displayID:       dispID,
		}
		metas = append(metas, meta)
		if sid != "" {
			stackCounts[sid]++
			stackMembers[sid] = append(stackMembers[sid], meta)
		}
	}
	for sid := range stackMembers {
		slices.SortStableFunc(stackMembers[sid], func(a, b widgetRowMeta) int {
			if a.stackOrder != b.stackOrder {
				return cmp.Compare(a.stackOrder, b.stackOrder)
			}
			return cmp.Compare(a.id, b.id)
		})
	}
	for idx, item := range raw {
		widget, ok := item.(map[string]any)
		if !ok || idx >= len(metas) {
			continue
		}
		meta := metas[idx]
		id := meta.id
		kind := meta.kind
		size := meta.size
		curMat := normalizeWidgetMaterial(stateString(widget, "", "material"), a.Prefs.Dark)
		opacity := 1.0
		if v, ok := stateFloat(widget, "opacity"); ok {
			opacity = v
			if _, scaled := widget["scale"]; !scaled && math.Abs(v-.88) < .001 {
				opacity = 1
			}
		}
		hidden, _ := widget["hidden"].(bool)
		stackID := meta.stackID
		inStack := stackID != "" && stackCounts[stackID] >= 2
		// 统计同尺寸可合并的其它组件
		var sameSizePeers []widgetRowMeta
		if !inStack && !meta.locked {
			for _, other := range metas {
				if other.id != id && other.size == size && !other.locked {
					sameSizePeers = append(sameSizePeers, other)
				}
			}
		}
		stackPanelOpen := libState.expandedStackWidgetID == id && (inStack || len(sameSizePeers) > 0)
		cfgMap, _ := widget["config"].(map[string]any)
		cardColor := strings.TrimSpace(stateString(cfgMap, "", "cardColor"))
		rowH := float32(168)
		if curMat == "colorCard" {
			rowH += 44
		}
		if len(displays) > 1 {
			rowH += 40
		}
		if stackPanelOpen {
			rowH += 46
		}
		Panel(p, x, y, w, rowH, s.Container)
		Label(fmt.Sprintf("%s %s · %s · %s", kindLabel(kind), kind, widgetSizeGrid(size), widgetMaterialLabel(curMat)),
			x+22, y+16, 15, s.OnSurface, true, w-360)
		Label(fmt.Sprintf("%s · 透明度 %d%% · 拖动调整位置", widgetDisplayLabel(displays, widget), int(math.Round(opacity*100))),
			x+22, y+42, 11, s.OnSurfaceVariant, false, w-360)
		if inStack {
			Chip(p, "wr-stack-"+id, x+w-352, y+12, 104, 28, "智能叠放 ("+itoa(stackCounts[stackID])+")", stackPanelOpen, func() {
				if libState.expandedStackWidgetID == id {
					libState.expandedStackWidgetID = ""
				} else {
					libState.expandedStackWidgetID = id
				}
				libState.confirmRemoveStackWidget = ""
				a.requestRebuild()
			})
		} else if len(sameSizePeers) > 0 {
			Chip(p, "wr-stack-join-"+id, x+w-344, y+12, 96, 28, "+ 加入叠放", stackPanelOpen, func() {
				if libState.expandedStackWidgetID == id {
					libState.expandedStackWidgetID = ""
				} else {
					libState.expandedStackWidgetID = id
				}
				libState.confirmRemoveStackWidget = ""
				a.requestRebuild()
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
		curSubY := y + 160
		if curMat == "colorCard" {
			Label("彩卡色", x+22, curSubY+8, 11, s.OnSurfaceVariant, true, 44)
			defRGB := widgetDefaultCardColorRGB(kind)
			curRGB := defRGB
			colorDesc := "自动语义色"
			if parsed, ok := parseHexColor(cardColor); ok {
				curRGB = parsed
				colorDesc = strings.ToUpper(cardColor)
			}
			ui.Box().Style(
				mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x+68), mygostyle.Top(curSubY+4),
				mygostyle.Width(24), mygostyle.Height(24), mygostyle.Radius(7),
				mygostyle.Background(Col(curRGB)),
				mygostyle.BorderWidth(1), mygostyle.BorderColor(AlphaCol(s.OnSurface, 0.16)),
			).IgnoreInput(true)
			pickerKey := "widget-card-color-" + id
			widgetID := id
			widgetKind := kind
			pickBtn := Button(p, pickerKey, x+100, curSubY, 128, 32, colorDesc, "", true, a.Connected, func() {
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
				Button(p, "wr-color-reset-"+id, x+236, curSubY, 84, 32, "恢复自动", "", true, a.Connected, func() {
					a.command("widgetUpdate", map[string]any{
						"id":          widgetID,
						"configPatch": map[string]any{"cardColor": ""},
					})
				})
			}
			curSubY += 44
		}
		// 多显示器跨屏迁移快捷芯片（叠放组自动整组迁移）
		if len(displays) > 1 {
			Label("显示器", x+22, curSubY+8, 11, s.OnSurfaceVariant, true, 44)
			dx := x + 68
			for di, disp := range displays {
				disp := disp
				dispID := disp.id
				dispLabel := disp.label
				if dispLabel == "" {
					dispLabel = fmt.Sprintf("显示器 %d", di+1)
				}
				cw := min(float32(132), max(float32(76), float32(len([]rune(dispLabel)))*12+24))
				if dx+cw > x+w-16 {
					break
				}
				selected := meta.displayID != "" && strings.EqualFold(meta.displayID, dispID)
				Chip(p, "wr-disp-"+id+"-"+itoa(di), dx, curSubY+2, cw, 28, dispLabel, selected, func() {
					targets := []string{id}
					if inStack {
						targets = targets[:0]
						for _, m := range stackMembers[stackID] {
							targets = append(targets, m.id)
						}
					}
					for _, tid := range targets {
						a.command("widgetUpdate", map[string]any{
							"id":              tid,
							"displayPosition": map[string]any{"display": dispID},
						})
					}
					a.pushToast("已移至 " + dispLabel)
				})
				dx += cw + 8
			}
			curSubY += 40
		}
		// 智能叠放内联管理面板（排序 / 智能轮换开关 / 加入同尺寸叠放 / 二次确认移出）
		if stackPanelOpen {
			if inStack {
				members := stackMembers[stackID]
				pos := 0
				groupAutoRotate := true
				for mi, m := range members {
					if m.id == id {
						pos = mi
					}
					if !m.stackAutoRotate {
						groupAutoRotate = false
					}
				}
				Label(fmt.Sprintf("叠放管理 · 第 %d/%d 张", pos+1, len(members)), x+22, curSubY+10, 11.5, s.OnSurfaceVariant, true, 128)
				bx := x + 154
				Chip(p, "wr-stack-up-"+id, bx, curSubY+4, 56, 28, "上移", false, func() {
					if pos <= 0 {
						return
					}
					reordered := append([]widgetRowMeta(nil), members...)
					reordered[pos-1], reordered[pos] = reordered[pos], reordered[pos-1]
					for oi, m := range reordered {
						a.command("widgetUpdate", map[string]any{"id": m.id, "stackOrder": oi})
					}
				})
				bx += 62
				Chip(p, "wr-stack-down-"+id, bx, curSubY+4, 56, 28, "下移", false, func() {
					if pos+1 >= len(members) {
						return
					}
					reordered := append([]widgetRowMeta(nil), members...)
					reordered[pos+1], reordered[pos] = reordered[pos], reordered[pos+1]
					for oi, m := range reordered {
						a.command("widgetUpdate", map[string]any{"id": m.id, "stackOrder": oi})
					}
				})
				bx += 62
				rotLabel := "智能轮换：开"
				if !groupAutoRotate {
					rotLabel = "智能轮换：关"
				}
				Chip(p, "wr-stack-rot-"+id, bx, curSubY+4, 102, 28, rotLabel, groupAutoRotate, func() {
					nextRot := !groupAutoRotate
					for _, m := range members {
						a.command("widgetUpdate", map[string]any{"id": m.id, "stackAutoRotate": nextRot})
					}
					if nextRot {
						a.pushToast("已开启该叠放组的智能上下文轮换")
					} else {
						a.pushToast("已关闭该叠放组的智能上下文轮换")
					}
				})
				bx += 110
				if libState.confirmRemoveStackWidget == id {
					Chip(p, "wr-stack-rm-ok-"+id, bx, curSubY+4, 76, 28, "确认移出", true, func() {
						libState.confirmRemoveStackWidget = ""
						libState.expandedStackWidgetID = ""
						a.command("widgetUpdate", map[string]any{"id": id, "stackId": "", "stackOrder": 0})
						a.pushToast("已移出智能叠放")
					})
					Chip(p, "wr-stack-rm-no-"+id, bx+82, curSubY+4, 52, 28, "取消", false, func() {
						libState.confirmRemoveStackWidget = ""
						a.requestRebuild()
					})
				} else {
					Chip(p, "wr-stack-rm-"+id, bx, curSubY+4, 76, 28, "移出叠放", false, func() {
						libState.confirmRemoveStackWidget = id
						a.requestRebuild()
					})
				}
			} else {
				Label("叠放到同尺寸组件", x+22, curSubY+10, 11.5, s.OnSurfaceVariant, true, 120)
				bx := x + 148
				for pi, peer := range sameSizePeers {
					peer := peer
					lbl := kindLabel(peer.kind)
					cw := min(float32(120), max(float32(68), float32(len([]rune(lbl)))*12+22))
					if bx+cw > x+w-16 {
						break
					}
					Chip(p, "wr-stack-merge-"+id+"-"+itoa(pi), bx, curSubY+4, cw, 28, lbl, false, func() {
						targetStack := peer.stackID
						nextOrder := 1
						if targetStack == "" {
							targetStack = "stack-" + peer.id
							a.command("widgetUpdate", map[string]any{"id": peer.id, "stackId": targetStack, "stackOrder": 0})
						} else {
							maxOrder := -1
							for _, m := range stackMembers[targetStack] {
								if m.stackOrder > maxOrder {
									maxOrder = m.stackOrder
								}
							}
							nextOrder = maxOrder + 1
						}
						a.command("widgetUpdate", map[string]any{"id": id, "stackId": targetStack, "stackOrder": nextOrder})
						libState.expandedStackWidgetID = ""
						a.pushToast("已与「" + kindLabel(peer.kind) + "」组成智能叠放")
					})
					bx += cw + 8
				}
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

func styleLabel(style string) string {
	for i, key := range widgetStyleKeys {
		if key == style {
			return widgetStyleLabels[i]
		}
	}
	return style
}
