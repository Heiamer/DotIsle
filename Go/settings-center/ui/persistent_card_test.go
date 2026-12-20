package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestPersistentModeCardDefaultsAndMutations(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	var lastCmd string
	var lastVal map[string]any
	app.onCommand = func(name string, value any) {
		lastCmd = name
		lastVal, _ = value.(map[string]any)
	}

	tt := ui.NewTester(func(c *ui.Context) {
		app.persistentModeCard(c, &app.Palette, 0, 0, 760)
	}, 780, 1600)
	tt.Frame()

	// 0. 默认为平时隐藏（active_only），点击「一直显示」后出现其它选项
	if snap := app.persistentConfigSnapshot(); snap["mode"] != "active_only" {
		t.Fatalf("default mode = %v, want active_only", snap["mode"])
	}
	if err := tt.Click("一直显示"); err != nil {
		t.Fatalf("click always_on: %v", err)
	}
	tt.Frame()

	// 1. 切换为排成一行
	if err := tt.Click("全部放在一排"); err != nil {
		t.Fatalf("click inline_strip: %v", err)
	}
	if lastCmd != "updatePersistent" {
		t.Fatalf("command = %q, want updatePersistent", lastCmd)
	}
	pObj, _ := lastVal["persistent"].(map[string]any)
	if pObj["layout_style"] != "inline_strip" {
		t.Fatalf("layout_style = %v, want inline_strip", pObj["layout_style"])
	}

	// 2. 只有两个模式：关闭后其余选项收起，再切回一直显示
	if err := tt.Click("关闭"); err != nil {
		t.Fatalf("click off: %v", err)
	}
	pObj, _ = lastVal["persistent"].(map[string]any)
	if pObj["mode"] != "active_only" {
		t.Fatalf("mode = %v, want active_only", pObj["mode"])
	}
	tt.Frame()
	if err := tt.Click("一直显示"); err != nil {
		t.Fatalf("click always_on again: %v", err)
	}
	tt.Frame()

	// 3. 选择一次只显示一个时自动切换到常驻内容页，避免只显示时钟
	if err := tt.Click("一次只看一个"); err != nil {
		t.Fatalf("click compact_pager: %v", err)
	}
	pObj, _ = lastVal["persistent"].(map[string]any)
	if pObj["layout_style"] != "compact_pager" || pObj["idle_content"] != "widget_pager" {
		t.Fatalf("layout/idle = %v/%v, want compact_pager/widget_pager", pObj["layout_style"], pObj["idle_content"])
	}
}

func persistentWidgetMode(snap map[string]any, id string) string {
	widgets, _ := snap["widgets"].([]any)
	for _, raw := range widgets {
		item, ok := raw.(map[string]any)
		if !ok || item["id"] != id {
			continue
		}
		mode, _ := item["interact_mode"].(string)
		return mode
	}
	return ""
}

func persistentWidgetEnabled(snap map[string]any, id string) (bool, bool) {
	widgets, _ := snap["widgets"].([]any)
	for _, raw := range widgets {
		item, ok := raw.(map[string]any)
		if !ok || item["id"] != id {
			continue
		}
		enabled, _ := item["enabled"].(bool)
		return enabled, true
	}
	return false, false
}

func TestPersistentConfigNormalizesLegacyModes(t *testing.T) {
	app := newTestApp(t)
	stored := map[string]any{
		"mode":         "always_on",
		"layout_style": "inline_strip",
		"widgets": []any{
			map[string]any{"id": "clock", "enabled": true, "interact_mode": "page_only"},
			map[string]any{"id": "weather", "enabled": true, "interact_mode": "expandable"},
			map[string]any{"id": "todo", "enabled": true, "interact_mode": "page_only"},
			map[string]any{"id": "ai_quota", "enabled": true, "interact_mode": "display_only"},
			map[string]any{"id": "notifications", "enabled": true, "interact_mode": "display_only"},
			map[string]any{"id": "cpu", "enabled": true, "interact_mode": "display_only"},
		},
	}
	app.State["persistent"] = stored
	snap := app.persistentConfigSnapshot()
	wantStrip := map[string]string{
		"clock": "display_only", "weather": "display_only", "todo": "expandable",
		"ai_quota": "expandable", "notifications": "expandable", "cpu": "display_only",
	}
	for id, want := range wantStrip {
		if got := persistentWidgetMode(snap, id); got != want {
			t.Fatalf("inline_strip %s mode = %q, want %q", id, got, want)
		}
	}

	stored["layout_style"] = "compact_pager"
	snap = app.persistentConfigSnapshot()
	wantPager := map[string]string{
		"clock": "page_only", "weather": "page_only", "todo": "expandable",
		"ai_quota": "expandable", "notifications": "expandable", "cpu": "page_only",
	}
	for id, want := range wantPager {
		if got := persistentWidgetMode(snap, id); got != want {
			t.Fatalf("compact_pager %s mode = %q, want %q", id, got, want)
		}
	}
	// 旧的贴边隐匿模式统一归为一直显示，不再出现在界面上。
	stored["mode"] = "edge_peek"
	if snap := app.persistentConfigSnapshot(); snap["mode"] != "always_on" {
		t.Fatalf("legacy edge_peek normalized to %v, want always_on", snap["mode"])
	}
	if stored["mode"] != "edge_peek" {
		t.Fatalf("stored mode mutated to %v", stored["mode"])
	}
	// 归一化只作用于快照副本，不改写底层状态，直到用户真正提交。
	if got := persistentWidgetMode(stored, "clock"); got != "page_only" {
		t.Fatalf("stored clock mode mutated to %q", got)
	}
	if got := persistentWidgetMode(stored, "todo"); got != "page_only" {
		t.Fatalf("stored todo mode mutated to %q", got)
	}
}

func TestPersistentWidgetToggleAndLayout(t *testing.T) {
	app := newTestApp(t)
	app.State["IslandKeepVisibleEnabled"] = true
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	app.onCommand = func(name string, value any) {}
	tt := ui.NewTester(func(c *ui.Context) {
		app.persistentModeCard(c, &app.Palette, 0, 0, 760)
	}, 780, 1600)
	tt.Frame()

	if mode := app.persistentConfigSnapshot()["mode"]; mode != "always_on" {
		t.Fatalf("mode = %v, want always_on", mode)
	}
	if got := persistentWidgetMode(app.persistentConfigSnapshot(), "todo"); got != "expandable" {
		t.Fatalf("default todo mode = %q, want expandable", got)
	}

	// 开关只控制是否显示，不再出现“点击展开 / 仅展示”模式按钮。待办提醒默认关闭。
	if err := tt.Click("显示 待办提醒"); err != nil {
		t.Fatalf("click todo toggle: %v", err)
	}
	tt.Frame()
	if enabled, ok := persistentWidgetEnabled(app.persistentConfigSnapshot(), "todo"); !ok || !enabled {
		t.Fatalf("todo enabled after toggle = %v (found=%v), want true", enabled, ok)
	}
	if err := tt.Click("显示 待办提醒"); err != nil {
		t.Fatalf("click todo toggle again: %v", err)
	}
	tt.Frame()
	if enabled, ok := persistentWidgetEnabled(app.persistentConfigSnapshot(), "todo"); !ok || enabled {
		t.Fatalf("todo enabled after second toggle = %v (found=%v), want false", enabled, ok)
	}
	if got := persistentWidgetMode(app.persistentConfigSnapshot(), "todo"); got != "expandable" {
		t.Fatalf("todo mode after toggle = %q, want expandable", got)
	}

	// 排序：把时钟下移一位。
	if err := tt.Click("下移 时钟"); err != nil {
		t.Fatalf("click move clock down: %v", err)
	}
	tt.Frame()
	widgets, _ := app.persistentConfigSnapshot()["widgets"].([]any)
	if first, _ := widgets[0].(map[string]any); first["id"] != "cpu" {
		t.Fatalf("first widget after reorder = %v, want cpu", first["id"])
	}

	// 切换到紧凑翻页：非详情内容归一化为 page_only，详情内容保持 expandable，且自动显示常驻内容页。
	if err := tt.Click("一次只看一个"); err != nil {
		t.Fatalf("click compact_pager: %v", err)
	}
	tt.Frame()
	snap := app.persistentConfigSnapshot()
	if snap["idle_content"] != "widget_pager" {
		t.Fatalf("idle_content = %v, want widget_pager", snap["idle_content"])
	}
	if got := persistentWidgetMode(snap, "clock"); got != "page_only" {
		t.Fatalf("clock mode in compact pager = %q, want page_only", got)
	}
	if got := persistentWidgetMode(snap, "todo"); got != "expandable" {
		t.Fatalf("todo mode in compact pager = %q, want expandable", got)
	}
}

func TestIslandPersistent60CardDirectAccess(t *testing.T) {
	app := newTestApp(t)
	app.Page = PageIsland60
	app.State["IslandKeepVisibleEnabled"] = true
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	app.onCommand = func(name string, value any) {}
	tok := theme60(&app.Palette)
	tt := ui.NewTester(func(c *ui.Context) {
		app.islandPersistent60(c, &tok, 0, 0, 900)
	}, 920, 1500)
	tt.Frame()

	// 预览里直接画出小条的样子，默认开着时钟 / CPU / 内存 / 网速。
	if !tt.HasText("这就是小条在屏幕上的样子。") || !tt.HasText("14:30") || !tt.HasText("CPU 23%") {
		t.Fatalf("preview missing default samples")
	}

	if err := tt.Click("显示 待办提醒"); err != nil {
		t.Fatalf("click todo toggle: %v", err)
	}
	tt.Frame()
	if enabled, ok := persistentWidgetEnabled(app.persistentConfigSnapshot(), "todo"); !ok || !enabled {
		t.Fatalf("todo enabled after toggle = %v (found=%v), want true", enabled, ok)
	}
	if !tt.HasText("待办 3 件") {
		t.Fatalf("preview did not add todo sample after enabling")
	}
	if err := tt.Click("显示 待办提醒"); err != nil {
		t.Fatalf("click todo toggle again: %v", err)
	}
	tt.Frame()
	if enabled, ok := persistentWidgetEnabled(app.persistentConfigSnapshot(), "todo"); !ok || enabled {
		t.Fatalf("todo enabled after second toggle = %v (found=%v), want false", enabled, ok)
	}

	// 全局防误触开关：默认允许点击交互（global_click_through=false），点击一次切换为穿透，再点恢复。
	if persistentBool(app.persistentConfigSnapshot(), "global_click_through", true) {
		t.Fatalf("expected global_click_through=false by default")
	}
	if err := tt.Click("允许点击灵动岛交互"); err != nil {
		t.Fatalf("click allow click interact off: %v", err)
	}
	tt.Frame()
	if !persistentBool(app.persistentConfigSnapshot(), "global_click_through", false) {
		t.Fatalf("expected global_click_through=true after disabling click interaction")
	}
	if err := tt.Click("允许点击灵动岛交互"); err != nil {
		t.Fatalf("click allow click interact on: %v", err)
	}
	tt.Frame()
	if persistentBool(app.persistentConfigSnapshot(), "global_click_through", true) {
		t.Fatalf("expected global_click_through=false after re-enabling click interaction")
	}

	// 总开关：点一下整行就能关闭，再点一下重新打开。
	if err := tt.Click("在屏幕上显示小条"); err != nil {
		t.Fatalf("click master switch off: %v", err)
	}
	tt.Frame()
	if snap := app.persistentConfigSnapshot(); snap["mode"] != "active_only" {
		t.Fatalf("mode = %v, want active_only", snap["mode"])
	}
	if !tt.HasText("小条已关闭") {
		t.Fatalf("preview did not show off state")
	}
	if err := tt.Click("在屏幕上显示小条"); err != nil {
		t.Fatalf("click master switch on: %v", err)
	}
	tt.Frame()
	if snap := app.persistentConfigSnapshot(); snap["mode"] != "always_on" {
		t.Fatalf("mode = %v, want always_on", snap["mode"])
	}

	if err := tt.Click("一次只看一个"); err != nil {
		t.Fatalf("click compact pager: %v", err)
	}
	tt.Frame()
	snap := app.persistentConfigSnapshot()
	if snap["layout_style"] != "compact_pager" || snap["idle_content"] != "widget_pager" {
		t.Fatalf("layout/idle = %v/%v, want compact_pager/widget_pager", snap["layout_style"], snap["idle_content"])
	}
	if got := persistentWidgetMode(snap, "clock"); got != "page_only" {
		t.Fatalf("clock mode = %q, want page_only", got)
	}
	if got := persistentWidgetMode(snap, "todo"); got != "expandable" {
		t.Fatalf("todo mode = %q, want expandable", got)
	}
	if err := tt.Click("更多设置"); err != nil {
		t.Fatalf("click more settings: %v", err)
	}
	if app.Page != PageIsland60 || app.islandSection60 != islandSectionInteraction {
		t.Fatalf("more settings navigated to page=%d section=%d, want PageIsland60/%d", app.Page, app.islandSection60, islandSectionInteraction)
	}
}
