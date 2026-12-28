// Widget-library behavior tests: category filtering, real search by Chinese
// name and kind key, explicit selection, no-result handling, per-kind sizing,
// material and opacity defaults, and the add-to-desktop command payload. No
// desktop core is started; commands are captured through App.onCommand.
package ui

import (
	"math"
	"strings"
	"testing"

	"github.com/egoist/mygo/ui"
)

// widgetLibraryTester renders the production panel at the given content width.
func widgetLibraryTester(app *App, w, h int) *ui.Tester {
	return ui.NewTester(app.viewDynamic(func() {
		app.widgetLibraryPanel(&app.Palette, 0, 0, float32(w))
	}), float32(w), float32(h))
}

func TestPreviewContentUsesPlacementReadingsAndIsolatesExamples(t *testing.T) {
	app := &App{State: map[string]any{
		"desktopWidgets": []any{map[string]any{"kind": "weather", "id": "real", "config": map[string]any{"city": "杭州"}}},
		"widgetData":     map[string]any{"real": map[string]any{"temperature": 15}},
	}}
	snapshot, source, example := app.previewContent("weather")
	if example || source["id"] != "real" || stateString(source, "", "config", "city") != "杭州" || snapshot["widgetData"].(map[string]any)["real"] == nil {
		t.Fatalf("missing live widget content: %v", source)
	}
	snapshot, source, example = app.previewContent("worldClock")
	if !example || source["id"] == nil || snapshot["widgetData"].(map[string]any)[source["id"].(string)] == nil || previewSource(app.State, "worldClock") != nil {
		t.Fatalf("example not isolated: %v", source)
	}
}

func widgetEntryKinds(entries []widgetLibraryEntry) string {
	kinds := make([]string, len(entries))
	for i, entry := range entries {
		kinds[i] = entry.kind
	}
	return strings.Join(kinds, ",")
}

func TestWidgetLibraryCategoryFilterCoversEveryKind(t *testing.T) {
	if len(widgetKindLabels) != 50 {
		t.Fatalf("widgetKindLabels = %d, want 50", len(widgetKindLabels))
	}
	seen := map[string]string{}
	for _, entry := range widgetKindLabels {
		category := widgetCategoryOf(entry.kind)
		if category == "全部" {
			t.Fatalf("kind %q is not in a specific category", entry.kind)
		}
		if prev, ok := seen[entry.kind]; ok {
			t.Fatalf("duplicate kind %q in %q and %q", entry.kind, prev, category)
		}
		seen[entry.kind] = category
	}
	want := map[string]int{"效率与日程": 21, "音乐与桌搭": 13, "硬件与性能": 16}
	app := newTestApp(t)
	total := 0
	for category, n := range want {
		app.setWidgetLibraryValue("_category", category)
		entries := app.widgetLibraryEntries()
		if len(entries) != n {
			t.Errorf("category %q has %d entries, want %d", category, len(entries), n)
		}
		for _, entry := range entries {
			if widgetCategoryOf(entry.kind) != category {
				t.Errorf("category %q contains %q (%s)", category, entry.kind, widgetCategoryOf(entry.kind))
			}
		}
		total += len(entries)
	}
	if total != len(widgetKindLabels) {
		t.Errorf("categories cover %d kinds, want %d", total, len(widgetKindLabels))
	}
	app.setWidgetLibraryValue("_category", "全部")
	if len(app.widgetLibraryEntries()) != len(widgetKindLabels) {
		t.Errorf("全部 shows %d kinds", len(app.widgetLibraryEntries()))
	}
}

func TestWidgetLibraryDefaultsAndOpacityClamp(t *testing.T) {
	app := newTestApp(t)
	if got := app.widgetLibraryMaterial(); got != "liquidGlass" {
		t.Errorf("default material = %q, want liquidGlass", got)
	}
	if got := app.widgetLibrarySize(); got != "medium" {
		t.Errorf("default library size = %q, want medium", got)
	}
	if got := app.widgetLibraryOpacity(); math.Abs(got-1) > 1e-9 {
		t.Errorf("default opacity = %v, want 1", got)
	}
	for raw, want := range map[string]float64{"0.01": 0.05, "9": 1, "junk": 1, "0.42": 0.42} {
		app.setWidgetLibraryValue("_opacity", raw)
		if got := app.widgetLibraryOpacity(); math.Abs(got-want) > 1e-9 {
			t.Errorf("opacity(%q) = %v, want %v", raw, got, want)
		}
	}
	for _, kind := range []string{"clock", "calendar", "photoFrame", "analogClock", "activityRings", "appFolder"} {
		if got := widgetKindDefaultSize(kind); got != "small" {
			t.Errorf("%s default size = %q, want small", kind, got)
		}
	}
	for _, kind := range []string{"music", "todos", "weather", "systemPro"} {
		if got := widgetKindDefaultSize(kind); got != "medium" {
			t.Errorf("%s default size = %q, want medium", kind, got)
		}
	}
	if len(widgetMaterials) != 5 {
		t.Fatalf("widgetMaterials = %d, want 5", len(widgetMaterials))
	}
	wantOrder := []string{"liquidGlass", "monetFrost", "colorCard", "solidDark", "solidLight"}
	for i, wantKey := range wantOrder {
		if widgetMaterials[i].key != wantKey {
			t.Errorf("widgetMaterials[%d] = %q, want %q", i, widgetMaterials[i].key, wantKey)
		}
	}
	if widgetMaterialLabel("") != "晶透玻璃" || widgetMaterialLabel("unknown") != "晶透玻璃" {
		t.Error("empty/unknown material labels should fall back to 晶透玻璃")
	}
	// 旧持久化值兼容：lumen -> liquidGlass，acrylic -> monetFrost，未知键回落 liquidGlass。
	for _, tc := range []struct {
		raw  string
		dark bool
		want string
	}{
		{"lumen", true, "liquidGlass"}, {"lumen", false, "liquidGlass"},
		{"acrylic", true, "monetFrost"}, {"acrylic", false, "monetFrost"},
		{"colorCard", false, "colorCard"},
		{"", true, "liquidGlass"}, {"", false, "liquidGlass"},
		{"solidDark", false, "solidDark"}, {"solidLight", true, "solidLight"},
	} {
		if got := normalizeWidgetMaterial(tc.raw, tc.dark); got != tc.want {
			t.Errorf("normalizeWidgetMaterial(%q, dark=%v) = %q, want %q", tc.raw, tc.dark, got, tc.want)
		}
	}
}

func TestWidgetGlassConfigPanelUpdatesSettings(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	var lastKey string
	var lastVal map[string]any
	app.onCommand = func(name string, value any) {
		if name == "update" {
			if m, ok := value.(map[string]any); ok {
				lastKey, _ = m["key"].(string)
				lastVal, _ = m["value"].(map[string]any)
			}
		}
	}
	tt := ui.NewTester(app.viewDynamic(func() {
		app.widgetGlassConfigPanel(&app.Palette, 0, 0, 900)
	}), 900, 500)
	if err := tt.Click("展开精调"); err != nil {
		t.Fatalf("click expand: %v", err)
	}
	tt.Frame()
	if err := tt.Click("实时映出背后窗口"); err != nil {
		t.Fatalf("click live mode: %v", err)
	}
	if lastKey != "DesktopWidgetGlass" || lastVal["backdropMode"] != "live" {
		t.Fatalf("expected DesktopWidgetGlass live update, got key=%q val=%v", lastKey, lastVal)
	}
	if err := tt.Click("大圆角 (38)"); err != nil {
		t.Fatalf("click large corner: %v", err)
	}
	if lastVal["cornerPreset"] != "large" {
		t.Fatalf("expected cornerPreset large, got %v", lastVal["cornerPreset"])
	}
	if err := tt.Click("恢复默认"); err != nil {
		t.Fatalf("click reset: %v", err)
	}
	if lastVal["backdropMode"] != "wallpaper" || lastVal["borderEnabled"] != true || lastVal["cornerPreset"] != "medium" {
		t.Fatalf("reset did not restore defaults: %v", lastVal)
	}
}

func TestWidgetLibraryAddCommandCarriesSelections(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	app.setWidgetLibraryValue("_opacity", "0.42")
	var got map[string]any
	app.onCommand = func(name string, value any) {
		if name == "widgetAdd" {
			got, _ = value.(map[string]any)
		}
	}
	tt := widgetLibraryTester(app, 900, 320)
	for _, label := range []string{"音乐与桌搭", "特大 4×4", "纯黑曜石"} {
		if err := tt.Click(label); err != nil {
			t.Fatalf("click %q: %v", label, err)
		}
	}
	if app.widgetLibraryCategory() != "音乐与桌搭" || app.widgetLibrarySize() != "large" ||
		app.widgetLibraryMaterial() != "solidDark" {
		t.Fatalf("selections = category %q size %q material %q", app.widgetLibraryCategory(),
			app.widgetLibrarySize(), app.widgetLibraryMaterial())
	}
	if err := tt.Click("+ 添加到桌面"); err != nil {
		t.Fatalf("click add: %v", err)
	}
	if got == nil {
		t.Fatal("widgetAdd command was not sent")
	}
	if got["kind"] != "music" {
		t.Errorf("kind = %v, want first 音乐与桌搭 kind music", got["kind"])
	}
	if got["size"] != "large" {
		t.Errorf("size = %v, want large", got["size"])
	}
	if got["material"] != "solidDark" {
		t.Errorf("material = %v, want selected solidDark", got["material"])
	}
	if opacity, ok := got["opacity"].(float64); !ok || math.Abs(opacity-0.42) > 1e-9 {
		t.Errorf("opacity = %v, want 0.42", got["opacity"])
	}
	if got["style"] != "original" {
		t.Errorf("style = %v, want original", got["style"])
	}
}

func TestWidgetLibrarySearchMatchesChineseNamesAndKindKeys(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	tt := widgetLibraryTester(app, 900, 320)
	if err := tt.Click("搜索组件"); err != nil {
		t.Fatalf("focus search: %v", err)
	}
	search := func(query, want string) {
		t.Helper()
		tt.Key(ui.Ctrl, ui.KeyA)
		tt.Type(query)
		tt.Frame()
		if got := widgetEntryKinds(app.widgetLibraryEntries()); got != want {
			t.Errorf("query %q -> %q, want %q", query, got, want)
		}
	}
	search("音乐", "music")
	if kind, ok := app.widgetLibrarySelectedKind(app.widgetLibraryEntries()); !ok || kind != "music" {
		t.Errorf("selection after 音乐 = %q, %v; want music", kind, ok)
	}
	search("WEATHER", "weather,weatherForecast") // kind key, case-insensitive
	search("相框", "photoFrame")
	search("月相", "moonPhase")
	search("黑胶", "vinylRecord")
}

func TestWidgetLibrarySearchRetainsCategoryFilter(t *testing.T) {
	app := newTestApp(t)
	app.setWidgetLibraryValue("_category", "音乐与桌搭")
	app.widgetLibraryState().query = " weather "
	if got := widgetEntryKinds(app.widgetLibraryEntries()); got != "" {
		t.Errorf("weather under 音乐与桌搭 = %q, want none", got)
	}
	app.widgetLibraryState().query = " MUSIC "
	if got := widgetEntryKinds(app.widgetLibraryEntries()); got != "music" {
		t.Errorf("MUSIC under 音乐与桌搭 = %q, want music", got)
	}
	app.setWidgetLibraryValue("_category", "效率与日程")
	app.widgetLibraryState().query = "天气"
	if got := widgetEntryKinds(app.widgetLibraryEntries()); got != "weather" {
		t.Errorf("天气 under 效率与日程 = %q, want weather", got)
	}
	app.widgetLibraryState().query = "   "
	if got := len(app.widgetLibraryEntries()); got != 21 {
		t.Errorf("blank query under 效率与日程 = %d entries, want 21", got)
	}
}

func TestWidgetLibrarySelectionTracksVisibleEntries(t *testing.T) {
	app := newTestApp(t)
	if kind, ok := app.widgetLibrarySelectedKind(app.widgetLibraryEntries()); !ok || kind != "clock" {
		t.Fatalf("initial selection = %q, %v; want first catalog kind clock", kind, ok)
	}
	app.setWidgetLibrarySelection("weather")
	if kind, ok := app.widgetLibrarySelectedKind(app.widgetLibraryEntries()); !ok || kind != "weather" {
		t.Fatalf("explicit selection = %q, %v; want weather", kind, ok)
	}
	// A visible selection survives a query that still shows it.
	app.widgetLibraryState().query = "天气"
	if kind, ok := app.widgetLibrarySelectedKind(app.widgetLibraryEntries()); !ok || kind != "weather" {
		t.Fatalf("selection under 天气 = %q, %v; want weather", kind, ok)
	}
	// Empty results clear the selection instead of keeping a hidden kind.
	app.widgetLibraryState().query = "照片"
	if entries := app.widgetLibraryEntries(); len(entries) != 0 {
		t.Fatalf("照片 entries = %v, want none", widgetEntryKinds(entries))
	}
	if kind, ok := app.widgetLibrarySelectedKind(app.widgetLibraryEntries()); ok || kind != "" {
		t.Fatalf("selection with no results = %q, %v; want cleared", kind, ok)
	}
	// Clearing the empty query resets to the first visible entry, never a hidden one.
	app.widgetLibraryState().query = ""
	if kind, ok := app.widgetLibrarySelectedKind(app.widgetLibraryEntries()); !ok || kind != "clock" {
		t.Fatalf("selection after clearing query = %q, %v; want clock", kind, ok)
	}
	// Hiding the selection with a category resets it to that category's first kind.
	app.setWidgetLibrarySelection("weather")
	app.setWidgetLibraryValue("_category", "硬件与性能")
	if kind, ok := app.widgetLibrarySelectedKind(app.widgetLibraryEntries()); !ok || kind != "system" {
		t.Fatalf("hidden weather under 硬件与性能 = %q, %v; want system", kind, ok)
	}
	// Returning to a category that shows system preserves it.
	app.setWidgetLibraryValue("_category", "全部")
	if kind, ok := app.widgetLibrarySelectedKind(app.widgetLibraryEntries()); !ok || kind != "system" {
		t.Fatalf("selection after returning to 全部 = %q, %v; want preserved system", kind, ok)
	}
	// A query that shows the selection preserves it when cleared.
	app.widgetLibraryState().query = "系统"
	if kind, ok := app.widgetLibrarySelectedKind(app.widgetLibraryEntries()); !ok || kind != "system" {
		t.Fatalf("selection under 系统 = %q, %v; want system", kind, ok)
	}
	app.widgetLibraryState().query = ""
	if kind, ok := app.widgetLibrarySelectedKind(app.widgetLibraryEntries()); !ok || kind != "system" {
		t.Fatalf("selection after clearing 系统 = %q, %v; want preserved system", kind, ok)
	}
}

func TestWidgetLibraryNoResultsNeverAddsHiddenKind(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	var got map[string]any
	app.onCommand = func(name string, value any) {
		if name == "widgetAdd" {
			got, _ = value.(map[string]any)
		}
	}
	app.widgetLibraryState().query = "没有这个组件zzz"
	tt := widgetLibraryTester(app, 900, 320)
	tt.Frame()
	if entries := app.widgetLibraryEntries(); len(entries) != 0 {
		t.Fatalf("no-result entries = %v", widgetEntryKinds(entries))
	}
	if app.widgetLibraryState().selected != "" {
		t.Fatalf("no-result selection = %q, want cleared", app.widgetLibraryState().selected)
	}
	if !tt.HasText("未选择组件") {
		t.Error("panel should state that nothing is selected")
	}
	// A disabled button still accepts a click event but must not run its handler.
	_ = tt.Click("+ 添加到桌面")
	if got != nil {
		t.Fatalf("no-result add sent %v, want no command", got)
	}
	// Clearing restores a real selection but still sends nothing by itself.
	app.widgetLibraryState().query = ""
	tt.Frame()
	if kind, ok := app.widgetLibrarySelectedKind(app.widgetLibraryEntries()); !ok || kind != "clock" {
		t.Fatalf("selection after clearing = %q, %v; want clock", kind, ok)
	}
	if got != nil {
		t.Fatalf("clearing sent %v, want no command", got)
	}
}

func TestWidgetLibraryAddUsesExplicitSelectedKind(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	app.setWidgetLibrarySelection("weather") // not the first catalog kind
	app.setWidgetLibraryValue("_defaultSize", "small")
	app.setWidgetLibraryValue("_material", "lumen") // 旧持久化值：添加时按系统深浅色回落
	app.setWidgetLibraryValue("_opacity", "0.42")
	var got map[string]any
	app.onCommand = func(name string, value any) {
		if name == "widgetAdd" {
			got, _ = value.(map[string]any)
		}
	}
	tt := widgetLibraryTester(app, 900, 320)
	tt.Frame()
	if err := tt.Click("+ 添加到桌面"); err != nil {
		t.Fatalf("click add: %v", err)
	}
	if got == nil {
		t.Fatal("widgetAdd command was not sent")
	}
	if got["kind"] != "weather" {
		t.Errorf("kind = %v, want selected weather", got["kind"])
	}
	if got["size"] != "small" || got["material"] != "liquidGlass" || got["style"] != "original" {
		t.Errorf("payload = %v, want small/liquidGlass(legacy lumen upgrade)/original", got)
	}
	if opacity, ok := got["opacity"].(float64); !ok || math.Abs(opacity-0.42) > 1e-9 {
		t.Errorf("opacity = %v, want 0.42", got["opacity"])
	}
}

func TestWidgetLibraryAddDisabledCases(t *testing.T) {
	cases := []struct {
		name  string
		setup func(*App)
	}{
		{"disconnected", func(a *App) { a.Connected = false }},
		{"capacity", func(a *App) { a.State["desktopWidgets"] = make([]any, 48) }},
		{"no-results", func(a *App) { a.widgetLibraryState().query = "没有任何匹配zzz" }},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			app := newTestApp(t)
			app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
			calls := 0
			app.onCommand = func(name string, value any) {
				if name == "widgetAdd" {
					calls++
				}
			}
			tc.setup(app)
			tt := widgetLibraryTester(app, 900, 320)
			tt.Frame()
			kind, hasSelection := app.widgetLibrarySelectedKind(app.widgetLibraryEntries())
			if app.widgetLibraryCanAdd(hasSelection) {
				t.Fatalf("%s should not be addable (kind %q, selection %v)", tc.name, kind, hasSelection)
			}
			// A disabled button still accepts a click event but must not run its handler.
			_ = tt.Click("+ 添加到桌面")
			if calls != 0 {
				t.Fatalf("%s sent %d widgetAdd commands, want 0", tc.name, calls)
			}
		})
	}
}

func TestWidgetLibraryFilterAndSearchFitContentWidth(t *testing.T) {
	for _, w := range []float32{560, 720, 900, 1200} {
		searchW := widgetLibrarySearchWidth(w)
		right := w - 24
		if left := right - searchW; searchW < 140 || left < 24 || right > w {
			t.Errorf("w=%v search rect %.1f..%.1f overflows the 24 DIP inset", w, left, right)
		}
		scale := widgetLibraryCategoryScale(w)
		const base = 108 + 126*3
		total := base*scale + 24
		if 24+total > w-24+0.01 {
			t.Errorf("w=%v category chips end at %.1f, past the %.1f inset", w, 24+total, w-24)
		}
		if scale <= 0 || scale > 1 {
			t.Errorf("w=%v category scale = %v, want (0,1]", w, scale)
		}
	}
	if got := widgetLibrarySearchWidth(900); got != 244 {
		t.Errorf("search width at 900 = %v, want 244", got)
	}
	if got := widgetLibraryCategoryScale(900); got != 1 {
		t.Errorf("category scale at 900 = %v, want 1", got)
	}
}

func TestWidgetLibrarySearchUsableAtNarrowContentWidth(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	tt := widgetLibraryTester(app, 560, 320)
	if err := tt.Click("搜索组件"); err != nil {
		t.Fatalf("focus narrow search: %v", err)
	}
	tt.Type("天气")
	tt.Frame()
	if got := widgetEntryKinds(app.widgetLibraryEntries()); got != "weather" {
		t.Fatalf("narrow search -> %q, want weather", got)
	}
	if !tt.HasText("已选：天气") {
		t.Error("narrow panel should show the explicit selection")
	}
	if r, ok := tt.Find("搜索组件"); ok && (r.X < 0 || r.X+r.W > 560) {
		t.Errorf("search label at %.1f..%.1f overflows 560", r.X, r.X+r.W)
	}
}

func TestWidgetLibraryOpacitySliderUsesInverseMapping(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	delete(sliderDrags, "WidgetLibraryOpacity")
	app.setWidgetLibraryValue("_opacity", "0.42")
	tt := widgetLibraryTester(app, 900, 320)
	tt.Frame()
	st := sliderDrags["WidgetLibraryOpacity"]
	if st == nil {
		t.Fatal("opacity slider state missing")
	}
	if want := widgetLibraryOpacityFraction(0.42); math.Abs(st.frac-want) > 1e-9 {
		t.Fatalf("committed 0.42 -> thumb %v, want %v", st.frac, want)
	}
	for _, raw := range []string{"0.05", "1.00", "0.525"} {
		app.setWidgetLibraryValue("_opacity", raw)
		app.Refresh()
		tt.Frame()
		st = sliderDrags["WidgetLibraryOpacity"]
		value := app.widgetLibraryOpacity()
		fraction := widgetLibraryOpacityFraction(value)
		if math.Abs(st.frac-fraction) > 1e-9 {
			t.Errorf("committed %q -> thumb %v, want %v", raw, st.frac, fraction)
		}
		if back := widgetLibraryOpacityValue(fraction); math.Abs(back-value) > 1e-9 {
			t.Errorf("fraction for %q round-trips to %v, want %v", raw, back, value)
		}
	}
	// A pointer release at the track midpoint commits 52.5%; the next frame
	// keeps the thumb at the inverse-mapped fraction instead of jumping to it.
	app.setWidgetLibraryValue("_opacity", "0.88")
	app.Refresh()
	tt.Frame()
	tt.ClickAt(ui.Point{X: 463 + 365/2, Y: 185})
	tt.Frame()
	got := app.widgetLibraryOpacity()
	if math.Abs(got-0.525) > 0.02 {
		t.Fatalf("midpoint drag committed %.3f, want ~0.525", got)
	}
	fraction := widgetLibraryOpacityFraction(got)
	if math.Abs(sliderDrags["WidgetLibraryOpacity"].frac-fraction) > 0.006 {
		t.Fatalf("thumb %v, want inverse of committed value %v", sliderDrags["WidgetLibraryOpacity"].frac, fraction)
	}
	tt.Frame()
	if math.Abs(sliderDrags["WidgetLibraryOpacity"].frac-fraction) > 0.006 {
		t.Fatalf("thumb jumped on the next frame: %v, want %v", sliderDrags["WidgetLibraryOpacity"].frac, fraction)
	}
}

func TestWidgetLibraryGallerySelectionAndNoResults(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	var got map[string]any
	app.onCommand = func(name string, value any) {
		if name == "widgetAdd" {
			got, _ = value.(map[string]any)
		}
	}
	clipH = 1700 // isolated gallery render uses the tester viewport, not a prior page clip
	for i := range app.Scroll {
		app.Scroll[i].ScrollTo(0, 520) // gallery cards start below the library, material and collapsed glass summary
	}
	tt := ui.NewTester(app.viewDynamic(func() {
		app.appleWidgetsGallery(0, 0, 900)
	}), 900, 1700)
	if kind, ok := app.widgetLibrarySelectedKind(app.widgetLibraryEntries()); !ok || kind != "clock" {
		t.Fatalf("gallery initial selection = %q, %v; want clock", kind, ok)
	}
	// The first card's preview stage is the explicit selection target.
	tt.ClickAt(ui.Point{X: 60, Y: 680})
	tt.Frame()
	if got := app.widgetLibraryState().selected; got != "clock" {
		t.Fatalf("first card selected %q, want clock", got)
	}
	// The second card is calendar; clicking its stage moves the selection.
	tt.ClickAt(ui.Point{X: 500, Y: 680})
	tt.Frame()
	if got := app.widgetLibraryState().selected; got != "calendar" {
		t.Fatalf("second card selected %q, want calendar", got)
	}
	if !tt.HasText("已选 日历") {
		t.Error("gallery heading should name the selected kind")
	}
	// No results: no cards, no selection, message shown, add disabled.
	app.widgetLibraryState().query = "没有任何匹配zzz"
	app.Refresh()
	tt.Frame()
	if entries := app.widgetLibraryEntries(); len(entries) != 0 {
		t.Fatalf("gallery no-result entries = %v", widgetEntryKinds(entries))
	}
	if app.widgetLibraryState().selected != "" {
		t.Fatalf("gallery no-result selection = %q, want cleared", app.widgetLibraryState().selected)
	}
	if !tt.HasText("没有匹配的组件") {
		t.Error("gallery should show the no-results message")
	}
	// A disabled button still accepts a click event but must not run its handler.
	_ = tt.Click("+ 添加到桌面")
	if got != nil {
		t.Fatalf("gallery no-result add sent %v, want no command", got)
	}
}

func TestWidgetLibraryOpacityHelpers(t *testing.T) {
	cases := []struct {
		value    float64
		fraction float64
	}{
		{0.05, 0},
		{1, 1},
		{0.525, 0.5},
		{0.88, (0.88 - 0.05) / 0.95},
	}
	for _, c := range cases {
		if got := widgetLibraryOpacityFraction(c.value); math.Abs(got-c.fraction) > 1e-9 {
			t.Errorf("fraction(%v) = %v, want %v", c.value, got, c.fraction)
		}
		if got := widgetLibraryOpacityValue(c.fraction); math.Abs(got-c.value) > 1e-9 {
			t.Errorf("value(%v) = %v, want %v", c.fraction, got, c.value)
		}
		if got := widgetLibraryOpacityValue(widgetLibraryOpacityFraction(c.value)); math.Abs(got-c.value) > 1e-9 {
			t.Errorf("round trip %v -> %v", c.value, got)
		}
	}
}
