// Widget-library behavior tests: category filtering, real search by Chinese
// name and kind key, explicit selection, no-result handling, per-kind sizing,
// material and opacity defaults, and the add-to-desktop command payload. No
// desktop core is started; commands are captured through App.onCommand.
package ui

import (
	"math"
	"strings"
	"testing"

	"dotisle/settings/i18n"
	"github.com/egoist/mygo/ui"
)

// widgetLibraryTester renders the production panel at the given content width.
func widgetLibraryTester(app *App, w, h int) *ui.Tester {
	return ui.NewTester(func(c *ui.Context) {
		app.widgetLibraryPanel(c, &app.Palette, 0, 0, float32(w))
	}, w, h)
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
	if len(widgetKindLabels) != 42 {
		t.Fatalf("widgetKindLabels = %d, want 42", len(widgetKindLabels))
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
	want := map[string]int{"效率与日程": 18, "音乐与桌搭": 10, "硬件与性能": 14}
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
	if got := app.widgetLibraryMaterial(); got != "solidLight" {
		t.Errorf("default material = %q, want solidLight", got)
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
	if len(widgetMaterials) != 4 {
		t.Fatalf("widgetMaterials = %d, want 4 (solidDark/solidLight/couiLight/couiDark)", len(widgetMaterials))
	}
	if widgetMaterials[0].key != "solidDark" || widgetMaterials[1].key != "solidLight" ||
		widgetMaterials[2].key != "couiLight" || widgetMaterials[3].key != "couiDark" {
		t.Errorf("widgetMaterials = %v/%v/%v/%v, want solidDark/solidLight/couiLight/couiDark",
			widgetMaterials[0].key, widgetMaterials[1].key, widgetMaterials[2].key, widgetMaterials[3].key)
	}
	prevLang := i18n.Locale()
	i18n.SetLanguage(i18n.LangZhCN)
	defer i18n.SetLanguage(prevLang)
	if widgetMaterialLabel("") != "纯黑曜石" || widgetMaterialLabel("lumen") != "纯黑曜石" || widgetMaterialLabel("unknown") != "纯黑曜石" {
		t.Error("empty/lumen/unknown material labels should fall back to 纯黑曜石")
	}
	if widgetMaterialLabel("couiLight") != "ColorOS 浅色" || widgetMaterialLabel("couiDark") != "ColorOS 深色" {
		t.Errorf("coui material labels = %q / %q", widgetMaterialLabel("couiLight"), widgetMaterialLabel("couiDark"))
	}
	i18n.SetLanguage(i18n.LangEnUS)
	if widgetMaterialLabel("couiLight") != "ColorOS Light" || widgetMaterialLabel("couiDark") != "ColorOS Dark" {
		t.Errorf("coui en-US material labels = %q / %q", widgetMaterialLabel("couiLight"), widgetMaterialLabel("couiDark"))
	}
	i18n.SetLanguage(i18n.LangZhCN)
	// 旧持久化值兼容：lumen / acrylic 及未知键按系统深浅色回落到两档，m3eLight/m3eDark 映射到 couiLight/couiDark。
	for _, tc := range []struct {
		raw  string
		dark bool
		want string
	}{
		{"lumen", true, "solidDark"}, {"lumen", false, "solidLight"},
		{"acrylic", true, "solidDark"}, {"acrylic", false, "solidLight"},
		{"", true, "solidDark"}, {"", false, "solidLight"},
		{"solidDark", false, "solidDark"}, {"solidLight", true, "solidLight"},
		{"couiLight", true, "couiLight"}, {"couiDark", false, "couiDark"},
		{"m3eLight", true, "couiLight"}, {"m3eDark", false, "couiDark"},
	} {
		if got := normalizeWidgetMaterial(tc.raw, tc.dark); got != tc.want {
			t.Errorf("normalizeWidgetMaterial(%q, dark=%v) = %q, want %q", tc.raw, tc.dark, got, tc.want)
		}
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
	tt := ui.NewTester(func(c *ui.Context) {
		app.appleWidgetsGallery(c, 0, 0, 900)
	}, 900, 760)
	for _, label := range []string{"音乐与桌搭 (10)", "特大 4×4", "纯黑曜石"} {
		if err := tt.Click(label); err != nil {
			t.Fatalf("click %q: %v", label, err)
		}
	}
	if app.widgetLibraryCategory() != "音乐与桌搭" || app.widgetLibrarySize() != "large" ||
		app.widgetLibraryMaterial() != "solidDark" {
		t.Fatalf("selections = category %q size %q material %q", app.widgetLibraryCategory(),
			app.widgetLibrarySize(), app.widgetLibraryMaterial())
	}
	if err := tt.Click("添加到桌面"); err != nil {
		t.Fatalf("click card add: %v", err)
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
	search("WEATHER", "weather") // kind key, case-insensitive
	search("相框", "photoFrame")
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
	if got := len(app.widgetLibraryEntries()); got != 18 {
		t.Errorf("blank query under 效率与日程 = %d entries, want 18", got)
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
	tt := ui.NewTester(func(c *ui.Context) {
		app.appleWidgetsGallery(c, 0, 0, 900)
	}, 900, 760)
	tt.Frame()
	if entries := app.widgetLibraryEntries(); len(entries) != 0 {
		t.Fatalf("no-result entries = %v", widgetEntryKinds(entries))
	}
	if app.widgetLibraryState().selected != "" {
		t.Fatalf("no-result selection = %q, want cleared", app.widgetLibraryState().selected)
	}
	if !tt.HasText("没有匹配的组件") {
		t.Error("gallery should state that no widgets match")
	}
	if tt.HasText("+ 添加到桌面") {
		t.Error("duplicate top-bar add button should not exist")
	}
	if _, ok := tt.Find("添加到桌面"); ok {
		t.Error("no-result state should not render any add button")
	}
	if got != nil {
		t.Fatalf("no-result state sent %v, want no command", got)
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
	app.widgetLibraryState().query = "weather"
	app.setWidgetLibraryValue("_defaultSize", "small")
	app.setWidgetLibraryValue("_sizeOverride", "1")
	app.setWidgetLibraryValue("_material", "lumen") // 旧持久化值：添加时按系统深浅色回落
	app.setWidgetLibraryValue("_opacity", "0.42")
	var got map[string]any
	app.onCommand = func(name string, value any) {
		if name == "widgetAdd" {
			got, _ = value.(map[string]any)
		}
	}
	tt := ui.NewTester(func(c *ui.Context) {
		app.appleWidgetsGallery(c, 0, 0, 900)
	}, 900, 760)
	tt.Frame()
	if err := tt.Click("添加到桌面"); err != nil {
		t.Fatalf("click card add: %v", err)
	}
	if got == nil {
		t.Fatal("widgetAdd command was not sent")
	}
	if got["kind"] != "weather" {
		t.Errorf("kind = %v, want selected weather", got["kind"])
	}
	if got["size"] != "small" || got["material"] != "solidLight" || got["style"] != "original" {
		t.Errorf("payload = %v, want small/solidLight(legacy lumen fallback)/original", got)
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
		{"capacity", func(a *App) {
			a.State["desktopWidgets"] = make([]any, 16)
			a.setWidgetLibraryTab(widgetTabGallery)
		}},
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
			tt := ui.NewTester(func(c *ui.Context) {
				app.appleWidgetsGallery(c, 0, 0, 900)
			}, 900, 760)
			tt.Frame()
			kind, hasSelection := app.widgetLibrarySelectedKind(app.widgetLibraryEntries())
			if app.widgetLibraryCanAdd(hasSelection) {
				t.Fatalf("%s should not be addable (kind %q, selection %v)", tc.name, kind, hasSelection)
			}
			// A disabled button still accepts a click event but must not run its handler.
			_ = tt.Click("添加到桌面")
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
	tt := widgetLibraryTester(app, 560, 160)
	if err := tt.Click("搜索组件"); err != nil {
		t.Fatalf("focus narrow search: %v", err)
	}
	tt.Type("天气")
	tt.Frame()
	if got := widgetEntryKinds(app.widgetLibraryEntries()); got != "weather" {
		t.Fatalf("narrow search -> %q, want weather", got)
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
	tt := widgetLibraryTester(app, 900, 160)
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
	tt.Frame()
	sr, ok := tt.Find("WidgetLibraryOpacity")
	if !ok {
		t.Fatal("opacity slider rect not found")
	}
	tt.ClickAt(sr.X+sr.W/2, sr.Y+sr.H/2)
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
	// First row of gallery cards is above the fold with zero scroll.
	tt := ui.NewTester(func(c *ui.Context) {
		app.appleWidgetsGallery(c, 0, 0, 900)
	}, 900, 760)
	if kind, ok := app.widgetLibrarySelectedKind(app.widgetLibraryEntries()); !ok || kind != "clock" {
		t.Fatalf("gallery initial selection = %q, %v; want clock", kind, ok)
	}
	// The first card's preview stage is the explicit selection target (y ≈ 248..432).
	tt.ClickAt(60, 310)
	tt.Frame()
	if got := app.widgetLibraryState().selected; got != "clock" {
		t.Fatalf("first card selected %q, want clock", got)
	}
	// The second card is calendar; clicking its stage moves the selection.
	tt.ClickAt(500, 310)
	tt.Frame()
	if got := app.widgetLibraryState().selected; got != "calendar" {
		t.Fatalf("second card selected %q, want calendar", got)
	}
	if !tt.HasText("已选 日历") {
		t.Error("gallery heading should name the selected kind")
	}
	// No results: no cards, no selection, message shown, no add button.
	app.widgetLibraryState().query = "没有任何匹配zzz"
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
	if _, ok := tt.Find("添加到桌面"); ok {
		t.Error("gallery no-result should not render any add button")
	}
	if got != nil {
		t.Fatalf("gallery no-result sent %v, want no command", got)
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

func TestWidgetLibraryDefaultTabDependsOnPlacedCount(t *testing.T) {
	t.Run("zero placed defaults to Gallery above the fold", func(t *testing.T) {
		app := newTestApp(t)
		app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
		tt := ui.NewTester(func(c *ui.Context) {
			app.appleWidgetsGallery(c, 0, 0, 900)
		}, 900, 644)
		tt.Frame()
		if app.widgetLibraryTab() != widgetTabGallery {
			t.Fatalf("tab = %d, want widgetTabGallery", app.widgetLibraryTab())
		}
		for _, want := range []string{"已摆放组件 (0)", "组件库 (42)", "全部 (42)", "效率与日程 (18)", "音乐与桌搭 (10)", "硬件与性能 (14)", "添加到桌面"} {
			if !tt.HasText(want) {
				t.Errorf("missing expected text %q in Gallery tab", want)
			}
		}
		if tt.HasText("全部 (26)") || tt.HasText("两档材质对比") || tt.HasText("+ 添加到桌面") {
			t.Error("stale count, material showcase, or duplicate top add button should not be rendered")
		}
		// First row of gallery cards must fit above the fold on 760px (clipH=672) and 800px (clipH=644).
		r, ok := tt.Find("添加到桌面")
		if !ok {
			t.Fatal("first gallery card add button not found above the fold")
		}
		if r.Y+r.H > 644 {
			t.Errorf("first gallery card add button bottom %.1f exceeds 800px viewport clipH 644", r.Y+r.H)
		}
	})

	t.Run("placed widgets defaults to Active tab with zero scroll", func(t *testing.T) {
		app := newTestApp(t)
		app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
		app.State["desktopWidgets"] = []any{
			map[string]any{"id": "w1", "kind": "clock", "size": "small", "material": "solidDark", "opacity": 1.0},
		}
		tt := ui.NewTester(func(c *ui.Context) {
			app.appleWidgetsGallery(c, 0, 0, 900)
		}, 900, 644)
		tt.Frame()
		if app.widgetLibraryTab() != widgetTabActive {
			t.Fatalf("tab = %d, want widgetTabActive", app.widgetLibraryTab())
		}
		if !tt.HasText("已摆放组件 (1)") || !tt.HasText("组件库 (42)") {
			t.Error("missing tab switcher labels")
		}
		if !tt.HasText("时钟 · 2×2 · 纯黑曜石") {
			t.Errorf("missing plain Chinese placed row title; texts=%v", tt.Texts())
		}
		if tt.HasText("添加到桌面") {
			t.Error("Gallery cards should not render in Active tab")
		}
	})
}

func TestWidgetLibraryActiveTabEmptyStateAndSwitch(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	tt := ui.NewTester(func(c *ui.Context) {
		app.appleWidgetsGallery(c, 0, 0, 900)
	}, 900, 644)
	tt.Frame()
	if err := tt.Click("已摆放组件 (0)"); err != nil {
		t.Fatalf("click active tab: %v", err)
	}
	if app.widgetLibraryTab() != widgetTabActive {
		t.Fatalf("tab = %d, want widgetTabActive", app.widgetLibraryTab())
	}
	if !tt.HasText("前往组件库添加") {
		t.Fatal("Active tab empty state should show 前往组件库添加 button")
	}
	if err := tt.Click("前往组件库添加"); err != nil {
		t.Fatalf("click goto gallery: %v", err)
	}
	if app.widgetLibraryTab() != widgetTabGallery {
		t.Fatalf("tab after clicking 前往组件库添加 = %d, want widgetTabGallery", app.widgetLibraryTab())
	}
}

func TestWidgetLibraryNoVisibleKindJargon(t *testing.T) {
	checkNoKind := func(t *testing.T, texts []string) {
		t.Helper()
		for _, txt := range texts {
			if strings.Contains(strings.ToLower(txt), "kind") {
				t.Errorf("visible text exposes raw 'kind' jargon: %q", txt)
			}
		}
	}

	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	app.State["desktopWidgets"] = []any{
		map[string]any{"id": "w1", "kind": "analogClock", "size": "small", "material": "solidLight", "opacity": 1.0},
	}
	tt := ui.NewTester(func(c *ui.Context) {
		app.appleWidgetsGallery(c, 0, 0, 900)
	}, 900, 644)
	tt.Frame()
	checkNoKind(t, tt.Texts())

	if err := tt.Click("组件库 (42)"); err != nil {
		t.Fatalf("switch to gallery: %v", err)
	}
	checkNoKind(t, tt.Texts())

	app.widgetLibraryState().query = "没有匹配zzz"
	tt.Frame()
	checkNoKind(t, tt.Texts())
}

func TestWidgetThemePreviewSpecCouiAndClassicParity(t *testing.T) {
	if len(widgetKindLabels) != 42 {
		t.Fatalf("widgetKindLabels = %d, want 42 classic widgets preserved", len(widgetKindLabels))
	}

	light := widgetThemePreviewForMaterial("couiLight")
	if !light.isCoui {
		t.Fatal("couiLight should enable COUI preview spec")
	}
	if light.cardSurfaceRGB != 0xFFFFFF || math.Abs(light.cardSurfaceA-1.0) > 1e-6 {
		t.Errorf("couiLight surface = #%06X alpha %.3f, want #FFFFFF alpha 1.0", light.cardSurfaceRGB, light.cardSurfaceA)
	}
	if light.accentRGB != 0x0080FF {
		t.Errorf("couiLight accent = #%06X, want #0080FF", light.accentRGB)
	}
	if light.baseRadiusDP != 24 || light.scaledRadius(1.0) != 24 || math.Abs(float64(light.scaledRadius(0.5)-12)) > 1e-4 {
		t.Errorf("couiLight radius base=%.1f s1=%.1f s0.5=%.1f, want 24/24/12", light.baseRadiusDP, light.scaledRadius(1.0), light.scaledRadius(0.5))
	}

	dark := widgetThemePreviewForMaterial("couiDark")
	wantDarkAlpha := float64(0x1A) / 255
	if !dark.isCoui {
		t.Fatal("couiDark should enable COUI preview spec")
	}
	if dark.cardSurfaceRGB != 0xFFFFFF || math.Abs(dark.cardSurfaceA-wantDarkAlpha) > 1e-6 {
		t.Errorf("couiDark surface = #%06X alpha %.4f, want #1AFFFFFF (alpha %.4f)", dark.cardSurfaceRGB, dark.cardSurfaceA, wantDarkAlpha)
	}
	if dark.accentRGB != 0x1A8CFF {
		t.Errorf("couiDark accent = #%06X, want #1A8CFF", dark.accentRGB)
	}
	if dark.baseRadiusDP != 24 || dark.scaledRadius(1.0) != 24 || math.Abs(float64(dark.scaledRadius(0.5)-12)) > 1e-4 {
		t.Errorf("couiDark radius base=%.1f s1=%.1f s0.5=%.1f, want 24/24/12", dark.baseRadiusDP, dark.scaledRadius(1.0), dark.scaledRadius(0.5))
	}

	for _, classic := range []string{"solidLight", "solidDark", ""} {
		spec := widgetThemePreviewForMaterial(classic)
		if spec.isCoui || spec.scaledRadius(1.0) != 0 {
			t.Errorf("classic material %q unexpectedly enabled COUI preview spec: %+v", classic, spec)
		}
	}

	// Render gallery under all four themes and verify widgetAdd preserves each material key.
	for _, mat := range []string{"solidDark", "solidLight", "couiLight", "couiDark"} {
		app := newTestApp(t)
		app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
		app.setWidgetLibraryValue("_material", mat)
		var got map[string]any
		app.onCommand = func(name string, value any) {
			if name == "widgetAdd" {
				got, _ = value.(map[string]any)
			}
		}
		tt := ui.NewTester(func(c *ui.Context) {
			app.appleWidgetsGallery(c, 0, 0, 900)
		}, 900, 760)
		tt.Frame()
		if err := tt.Click("添加到桌面"); err != nil {
			t.Fatalf("material %q click add: %v", mat, err)
		}
		if got == nil || got["material"] != mat {
			t.Fatalf("material %q widgetAdd payload = %v, want material=%q", mat, got, mat)
		}
	}
}
