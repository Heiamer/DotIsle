// The widgets page (desktop_cards.rs gallery): per-kind size chips and style cards
// that add widgets through the island, plus the list of desktop widgets. Preview
// interiors render each kind's real content at its 1:1 desktop size (desktop_cards.rs
// card + widget_extras.rs render), scaled down by the card container exactly like
// the Rust gallery append transform. Original uses the live palette; the four other
// styles use fixed schemes approximating the Rust theme modules.
package ui

import (
	"fmt"
	"math"
	"sort"
	"strings"
	"time"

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

// widgetStyleCard draws one style card: live widget preview, style label, add button.
func (a *App) widgetStyleCard(c *ui.Context, p *Palette, x, y, cw float32, kind, size string, style int) {
	t := theme60(p)
	card60(c, &t, x, y, cw, 250, themes.RadiusCard60)
	dims := widgetDims(size)
	pw, ph := dims[0], dims[1]
	scale := float64(cw-32) / pw
	if 150/ph < scale {
		scale = 150 / ph
	}
	a.widgetPreview(c, p, kind, size, style,
		x+(cw-float32(pw*scale))/2, y+12, float32(pw*scale), float32(ph*scale))
	heading60(c, widgetStyleLabels[style], x+18, y+172, 15, t.text, cw-36)
	styleKey := widgetStyleKeys[style]
	Button60(c, &t, "add-"+kind+styleKey, x+16, y+206, cw-32, 32, "添加到桌面", "add", 0,
		a.widgetCount() < 16, func() {
			a.command("widgetAdd", map[string]any{
				"kind": kind, "size": size, "style": styleKey})
		})
}

var widgetStyleKeys = [5]string{"original", "miuix", "terminal", "pixel", "gallery"}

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

// widgetExtrasBody ports widget_extras.rs render for the nine information
// widgets: tinted rounded surface with a soft shadow, accent title and the
// Apple-style hierarchy of values.
func (a *App) widgetExtrasBody(c *ui.Context, ws *widgetScheme, kind, size string, ix, iy, iw, ih float32) {
	dark := ws.colors.Surface < 0x808080
	bg, fg, accent := extraColors(kind, dark)
	ui.Box(c).Absolute().Left(ix).Top(iy).Width(iw).Height(ih).Radius(24).
		Background(Col(bg)).
		Shadow(0, 3, 7, 0, ui.RGBA(0, 0, 0, 0.09))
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
	wLabel(c, ws, title, x, y, 14, accent, true, w)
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
			wLabel(c, ws, line, x, baseline+float32(i)*size*1.5, size, fg, false, w)
		}
	case "anniversary":
		wLabel(c, ws, "值得期待", x, baseline+8, boolSize(small, 22, 28), fg, true, w)
		wLabel(c, ws, "点击设置一个重要日期", x, baseline+66, 12, accent, false, w)
	case "weather":
		temperature := wdataFloat(data, "temperature", 18)
		code := int(wdataFloat(data, "code", 2))
		wLabel(c, ws, itoa(int(math.Round(temperature)))+"°", x, baseline+6,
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
		wLabel(c, ws, label, x, bottom-38, 12, fg, false, w)
		if large {
			high, hok := stateFloat(data, "high")
			low, lok := stateFloat(data, "low")
			if hok && lok {
				prefix := "最高 "
				if stateString(data, "", "dailyRangeKind") == "available-hourly-samples" {
					prefix = "预报范围 "
				}
				wLabel(c, ws, prefix+itoa(int(math.Round(high)))+"° / "+itoa(int(math.Round(low)))+"°", x, baseline+112, 14, fg, false, w)
			}
			wLabel(c, ws, stateString(data, "天气来源待更新", "source"), x, bottom-62, 10, accent, false, w)
		}
		if !small {
			name := "light_mode"
			if int(wdataFloat(data, "day", 1)) == 0 {
				name = "dark_mode"
			}
			Icon(c, name, ix+iw-77, baseline+7, 44, fg)
		}
	case "today":
		now := time.Now()
		wLabel(c, ws, itoa(int(now.Month()))+"月"+itoa(now.Day())+"日", x, baseline,
			boolSize(small, 24, 30), fg, true, w)
		wLabel(c, ws, itoa(a.pendingTodos())+" 件待办", x, baseline+52, 17, fg, true, w)
		wLabel(c, ws, itoa(a.runningTimers())+" 个计时进行中", x, baseline+82, 12, accent, false, w)
		if large {
			row := 0
			for _, t := range a.todoItems() {
				if t.Completed {
					continue
				}
				if row >= 4 {
					break
				}
				wLabel(c, ws, t.Title, x, baseline+132+float32(row)*30, 13, fg, false, w)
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
		wLabel(c, ws, text, x, baseline, boolSize(small, 44, 52), fg, true, w)
		wMeter(c, x, bottom-52, w-4, 13, float32(m.battery/100), accent, mix(bg, accent, 0.18))
		wLabel(c, ws, status, x, bottom-31, 11, accent, false, w)
	case "storage":
		free := wdataFloat(data, "free", 128000000000)
		total := wdataFloat(data, "total", 512000000000)
		wLabel(c, ws, itoa(int(math.Round(free/1e9)))+" GB", x, baseline,
			boolSize(small, 30, 40), fg, true, w)
		wLabel(c, ws, "C: 可用空间", x, baseline+53, 12, accent, false, w)
		wMeter(c, x, bottom-39, w, 8, float32(1-free/math.Max(total, 1)), accent, mix(bg, accent, 0.16))
		if large {
			wLabel(c, ws, "总容量 "+itoa(int(math.Round(total/1e9)))+" GB",
				x, baseline+110, 15, fg, false, w)
		}
	case "worldClock":
		wLabel(c, ws, wdataString(data, "clock", "09:41"), x, baseline+4,
			boolSize(small, 36, 56), fg, true, w)
		wLabel(c, ws, wdataString(data, "date", "11月12日"), x, bottom-35, 12, accent, false, w)
		if large {
			name := "dark_mode"
			if hour := wdataFloat(data, "hour", 9); hour >= 6 && hour < 18 {
				name = "light_mode"
			}
			Icon(c, name, x, baseline+108, 52, accent)
		}
	case "launcher":
		wLabel(c, ws, "添加入口", x, baseline+8, boolSize(small, 20, 28), fg, true, w)
		wLabel(c, ws, "点击选择常用程序或网页", x, bottom-32, 11, accent, false, w)
	case "focusStats":
		todayMs, week := a.widgetFocusStats()
		wLabel(c, ws, itoa(int(todayMs/60000)), x, baseline, boolSize(small, 39, 48), fg, true, w)
		wLabel(c, ws, "分钟 · 今日专注", x, baseline+58, 11, accent, false, w)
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
				ui.Box(c).Absolute().Left(x + float32(i)*cw).Top(bottom - 51 - bh).
					Width(cw - 8).Height(bh).Radius(5).Background(Col(accent))
			}
			wLabel(c, ws, "近七天 · 番茄专注与流程计时", x, bottom-32, 11, accent, false, w)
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
func wPanel(c *ui.Context, ws *widgetScheme, x, y, w, h float32, rgb uint32) {
	e := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(ws.radius).Background(Col(rgb))
	if !ws.terminal {
		alpha := 0.045
		if ws.colors.Surface < 0x808080 {
			alpha = 0.075
		}
		e.Border(1, AlphaCol(ws.colors.OnSurface, alpha))
	}
}

// wLabel draws one single-line preview label with the style's type treatment
// (widgets.rs label: the pixel size ramp and the Gallery serif display face).
func wLabel(c *ui.Context, ws *widgetScheme, text string, x, y, size float32, rgb uint32, bold bool, maxw float32) {
	size = rampSize(ws, size)
	face := ws.face
	if ws.serif != "" && size >= 20 {
		face = ws.serif
	}
	e := ui.Box(c).Absolute().Left(x).Top(y).Width(maxw)
	e.Children(func() {
		line := ui.Text(c, text).FontSize(size).FixedLineHeight(LineHeight(size)).
			TextColor(Col(rgb)).SingleLine()
		if face != "" {
			line.Font(face)
		}
		if bold {
			line.FontWeight(600)
		}
	})
}

// wCenter centers one line in a rect, like the calendar cells (text line_fixed).
func wCenter(c *ui.Context, ws *widgetScheme, text string, x, y, w, h, size float32, rgb uint32, bold bool) {
	size = rampSize(ws, size)
	face := ws.face
	if ws.serif != "" && size >= 20 {
		face = ws.serif
	}
	e := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Justify(ui.Center).AlignItems(ui.Center)
	e.Children(func() {
		line := ui.Text(c, text).FontSize(size).FixedLineHeight(LineHeight(size)).
			TextColor(Col(rgb)).SingleLine()
		if face != "" {
			line.Font(face)
		}
		if bold {
			line.FontWeight(600)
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
func wButton(c *ui.Context, ws *widgetScheme, x, y, w, h float32, text, icon string, tonal bool) {
	bg, fg := ws.colors.Primary, ws.colors.OnPrimary
	if tonal {
		bg, fg = ws.colors.SecondaryContainer, ws.colors.OnSecondaryContainer
	}
	e := ui.Row(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Justify(ui.Center).AlignItems(ui.Center).Gap(8).
		Radius(h / 2).Background(Col(bg))
	e.Children(func() {
		if icon != "" {
			if svg := Symbol(icon); svg != nil {
				ui.Icon(c, svg).FontSize(20).TextColor(Col(fg))
			}
		}
		line := ui.Text(c, text).Font(textFamily(text)).FontSize(14).FixedLineHeight(LineHeight(14)).
			TextColor(Col(fg)).FontWeight(600).SingleLine()
		if ws.face != "" {
			line.Font(ws.face)
		}
	})
}

// wMeter draws the rounded progress meter (widget_extras.rs meter).
func wMeter(c *ui.Context, x, y, w, h, progress float32, accent, track uint32) {
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(h / 2).Background(Col(track))
	if progress > 0 {
		ui.Box(c).Absolute().Left(x).Top(y).Width(w * float32(clamp01(float64(progress)))).Height(h).
			Radius(h / 2).Background(Col(accent))
	}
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

func styleLabel(style string) string {
	for i, key := range widgetStyleKeys {
		if key == style {
			return widgetStyleLabels[i]
		}
	}
	return style
}
