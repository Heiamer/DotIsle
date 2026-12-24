package ui

import (
	"os"
	"path/filepath"
	"testing"

	"github.com/egoist/mygo/ui"
)

func islandConsoleApp(t *testing.T) *App {
	t.Helper()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["pendingPage"] = ""
	a.Connected = true
	return a
}

func TestStartupSettingsOpenIslandPage(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	if err := os.WriteFile(filepath.Join(a.Data, "settings.json"), []byte(`{"ControlCenterStartPage":"overview"}`), 0644); err != nil {
		t.Fatal(err)
	}
	a.LoadStartupSettings()
	if a.Page != PageOverview60 {
		t.Fatalf("saved overview start page = %d", a.Page)
	}

	fresh := newTestApp(t)
	fresh.Shell60 = true
	fresh.Page = PageIsland60
	fresh.LoadStartupSettings()
	if fresh.Page != PageIsland60 {
		t.Fatalf("missing start page should stay on island, got %d", fresh.Page)
	}

	island := newTestApp(t)
	island.Shell60 = true
	island.Page = PageOverview60
	if err := os.WriteFile(filepath.Join(island.Data, "settings.json"), []byte(`{"ControlCenterStartPage":"island"}`), 0644); err != nil {
		t.Fatal(err)
	}
	island.LoadStartupSettings()
	if island.Page != PageIsland60 {
		t.Fatalf("island start page = %d", island.Page)
	}
}

func TestPendingSettingsWithoutPageLandsOnIsland(t *testing.T) {
	a := islandConsoleApp(t)
	a.Page = PageOverview60
	a.State["pendingPage"] = "settings-home"
	a.State["pendingRequestId"] = float64(4)
	a.applyPendingPage()
	if a.Page != PageIsland60 {
		t.Fatalf("unknown shell page landed on %d", a.Page)
	}
}

func TestIslandConsoleFirstScreenAndImmediateControls(t *testing.T) {
	RegisterFonts()
	a := islandConsoleApp(t)
	a.State["title"] = "夜曲"
	a.State["artist"] = "周杰伦"
	a.State["isPlaying"] = true
	a.State["canSeek"] = true
	a.State["duration"] = float64(200)
	a.State["position"] = float64(40)
	sent := map[string]any{}
	commands := []string{}
	a.onCommand = func(name string, value any) {
		commands = append(commands, name)
		if name == "update" {
			payload := value.(map[string]any)
			sent[payload["key"].(string)] = payload["value"]
			a.settings()[payload["key"].(string)] = payload["value"]
		}
	}
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
	for _, want := range []string{"岛此刻", "当前活动", "隐藏岛", "现在放在哪", "全屏时收起", "夜曲"} {
		if !tt.HasText(want) {
			t.Fatalf("island first screen missing %q: %v", want, tt.Texts())
		}
	}
	if tt.HasText("应用更改") {
		t.Fatal("island page still shows the draft apply bar")
	}
	if err := tt.Click("隐藏岛"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	foundToggle := false
	for _, name := range commands {
		if name == "toggleVisibility" {
			foundToggle = true
		}
	}
	if !foundToggle {
		t.Fatalf("show/hide did not send toggleVisibility: %v", commands)
	}
	hide, ok := tt.AccessByRole(ui.RoleButton, "全屏时收起")
	if !ok {
		t.Fatal("fullscreen hide switch missing")
	}
	tt.ClickAt(hide.Bounds.X+hide.Bounds.W/2, hide.Bounds.Y+hide.Bounds.H/2)
	tt.Frame()
	if sent["HideIslandWhenFullscreen"] != false {
		t.Fatalf("fullscreen hide = %#v", sent["HideIslandWhenFullscreen"])
	}
	if err := tt.Click("暂停播放"); err != nil {
		t.Fatal(err)
	}
}

func TestIslandConsoleCapabilitiesAndOverviewSplit(t *testing.T) {
	RegisterFonts()
	a := islandConsoleApp(t)
	a.settings()["TodoIslandEnabled"] = true
	a.settings()["NotificationsEnabled"] = true
	tt := ui.NewTester(a.View, WindowW60, 3600)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
	for _, want := range []string{"岛能做什么", "待办", "通知与验证码", "侧边与任务栏", "AI 额度", "未启用 · 去扩展管理"} {
		if !tt.HasText(want) {
			t.Fatalf("capability list missing %q", want)
		}
	}
	sent := ""
	a.onCommand = func(name string, value any) {
		if name != "update" {
			return
		}
		payload := value.(map[string]any)
		if payload["key"] == "TodoIslandEnabled" {
			sent = "TodoIslandEnabled"
			a.settings()["TodoIslandEnabled"] = payload["value"]
		}
	}
	info, ok := tt.AccessByRole(ui.RoleButton, "待办")
	if !ok {
		t.Fatal("todo capability toggle missing")
	}
	tt.ClickAt(info.Bounds.X+info.Bounds.W/2, info.Bounds.Y+info.Bounds.H/2)
	tt.Frame()
	if sent != "TodoIslandEnabled" || a.leafBool("TodoIslandEnabled", true) {
		t.Fatalf("todo island switch did not apply immediately: sent=%q on=%v", sent, a.leafBool("TodoIslandEnabled", true))
	}

	a.Page = PageOverview60
	tt.Frame()
	if tt.HasText("上一首") || tt.HasText("灵动岛显示") || tt.HasText("全屏自动隐藏") {
		t.Fatalf("overview still hosts island or music master controls: %v", tt.Texts())
	}
	if !tt.HasText("今日用机时长") {
		t.Fatal("overview lost daily usage")
	}
}

func TestIslandSettingsDuplicateControlsAreSummaries(t *testing.T) {
	RegisterFonts()
	a := islandConsoleApp(t)
	a.openSettings(130)
	tt := ui.NewTester(a.View, WindowW60, 1600)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
	if !tt.HasText("返回灵动岛") || !tt.HasText("去灵动岛") {
		t.Fatalf("settings leaf missing island return links: %v", tt.Texts())
	}
	if _, ok := tt.Find("HideIslandWhenFullscreen"); ok {
		t.Fatal("fullscreen hide is still writable in island interaction settings")
	}
	if err := tt.Click("返回灵动岛"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if a.Page != PageIsland60 {
		t.Fatalf("return link landed on %d", a.Page)
	}
}

func TestIslandConsoleClampsNativeValuesAndRetiresMini(t *testing.T) {
	RegisterFonts()
	a := islandConsoleApp(t)
	sent := map[string]any{}
	a.onCommand = func(name string, value any) {
		if name != "update" {
			return
		}
		payload := value.(map[string]any)
		sent[payload["key"].(string)] = payload["value"]
	}
	a.writeIslandNow("IslandTopGap", 32.0)
	if sent["IslandTopGap"] != 24.0 || a.islandDraft.topGap != 24 {
		t.Fatalf("top gap was not clamped to native range: sent=%v draft=%v", sent["IslandTopGap"], a.islandDraft.topGap)
	}
	a.writeIslandNow("MotionRadius", 99.0)
	if sent["MotionRadius"] != 48.0 || a.islandDraft.cornerRadius != 48 {
		t.Fatalf("radius was not clamped: sent=%v draft=%v", sent["MotionRadius"], a.islandDraft.cornerRadius)
	}
	a.writeIslandNow("IslandOpacity", 5.0)
	if sent["IslandOpacity"] != 25.0 {
		t.Fatalf("opacity = %v, want native minimum 25", sent["IslandOpacity"])
	}
	a.writeIslandNow("IslandSizeMode", "Mini")
	if sent["IslandSizeMode"] != "Classic" || a.islandDraft.sizeMode != "classic" {
		t.Fatalf("retired mini mode was not normalized: sent=%v draft=%q", sent["IslandSizeMode"], a.islandDraft.sizeMode)
	}
	a.writeIslandNow("IslandMaterial", "Acrylic")
	if sent["IslandMaterial"] != "SmokedCrystal" {
		t.Fatalf("legacy material alias sent as %v", sent["IslandMaterial"])
	}
	a.setIslandPlacement(2)
	if a.islandPlacementIndex() != 2 || a.nestedString("sideDock", "edge", "") != "Right" {
		t.Fatalf("right-side placement did not update optimistic dock state: index=%d edge=%q", a.islandPlacementIndex(), a.nestedString("sideDock", "edge", ""))
	}
	tt := ui.NewTester(a.View, WindowW60, 3600)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
	if tt.HasText("迷你胶囊") {
		t.Fatal("island console still exposes the retired mini capsule control")
	}
	if !tt.HasText("标准悬浮岛") {
		t.Fatal("island console lost the read-only standard island form")
	}
}

func TestIslandConsoleActivitySelectionTracksNativeState(t *testing.T) {
	RegisterFonts()
	a := islandConsoleApp(t)
	a.State["title"], a.State["artist"] = "夜曲", "周杰伦"
	a.State["components"] = []any{"music", "quota", "calendar"}
	a.State["activeComponent"] = "music"
	a.State["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": true},
		"readings": []any{map[string]any{"provider": "codex", "status": "ok"}},
	}
	a.State["calendarSync"] = map[string]any{
		"settings":       map[string]any{"enabled": true},
		"upcomingEvents": []any{map[string]any{"summary": "站会"}},
	}
	selected := ""
	a.onCommand = func(name string, value any) {
		if name == "islandSelect" {
			selected, _ = value.(string)
		}
	}
	tt := ui.NewTester(a.View, WindowW60, 3600)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
	if !tt.HasText("继续播放") {
		t.Fatalf("active music controls missing: %v", tt.Texts())
	}
	if err := tt.Click("切换到额度"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if selected != "quota" || !tt.HasText("AI 额度监控运行中") || !tt.HasText("已接入 1 个来源") {
		t.Fatalf("quota activity did not render its own controls: selected=%q texts=%v", selected, tt.Texts())
	}
	if tt.HasText("继续播放") || tt.HasText("暂停播放") {
		t.Fatal("quota activity still rendered music transport controls")
	}
	// An external wheel/tray switch changes activeComponent without touching the
	// local pick. The panel must follow the native selection instead of sticking.
	a.State["activeComponent"] = "calendar"
	tt.Frame()
	if !tt.HasText("站会") || !tt.HasText("打开日历同步") {
		t.Fatalf("activity panel ignored native selection change: %v", tt.Texts())
	}
	if tt.HasText("AI 额度监控运行中") {
		t.Fatal("stale local activity pick overrode native activeComponent")
	}
}

func TestIslandConsoleCapabilitiesUseRealExtensionState(t *testing.T) {
	a := islandConsoleApp(t)
	a.settings()["WidgetSystemEnabled"] = false
	a.settings()["MailExtensionEnabled"] = false
	a.State["reminderPlugins"] = map[string]any{
		"hydration": map[string]any{"enabled": false},
		"sedentary": map[string]any{"enabled": true},
	}
	a.State["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": true},
		"catalog":  []any{map[string]any{"id": "a"}, map[string]any{"id": "b"}, map[string]any{"id": "c"}},
		"readings": []any{map[string]any{"provider": "codex", "status": "ok"}},
	}
	caps := map[string]islandCapability{}
	for _, item := range a.islandCapabilities() {
		caps[item.id] = item
	}
	if got := caps["quota"].status; got != "已接入 1 个来源" {
		t.Fatalf("quota status counts catalog instead of connected readings: %q", got)
	}
	if got := caps["mail"].status; got != "未启用 · 去扩展管理" {
		t.Fatalf("disabled mail status = %q", got)
	}
	if got := caps["widgets"].status; got != "未启用 · 去扩展管理" || caps["widgets"].actionLabel != "去启用" {
		t.Fatalf("disabled widgets capability still offers a dead open action: %+v", caps["widgets"])
	}
	a.Page = PageIsland60
	caps["health"].action()
	if a.Page != PageSedentary60 {
		t.Fatalf("sedentary-only health action landed on page %d", a.Page)
	}
	a.Page = PageIsland60
	caps["widgets"].action()
	if a.Page != PageSettings || a.SettingsTab != tabExtensions {
		t.Fatalf("disabled widgets action landed on page=%d tab=%d", a.Page, a.SettingsTab)
	}
}

func TestIslandConsoleRejectedWriteRollsBack(t *testing.T) {
	a := islandConsoleApp(t)
	a.settings()["IslandTopGap"] = 12.0
	a.islandDraft = islandDraft60{}
	a.ensureIslandDraft60()
	a.onRequest = func(name string, value any) (map[string]any, error) {
		return map[string]any{"success": false, "message": "无效间距"}, nil
	}
	a.writeIslandNow("IslandTopGap", 20.0)
	if got := a.islandFloat("IslandTopGap", -1); got != 12 {
		t.Fatalf("rejected gap stayed optimistically at %v", got)
	}
	if a.islandDraft.topGap != 12 {
		t.Fatalf("rejected gap draft stayed at %v", a.islandDraft.topGap)
	}
}

func TestOverviewSecondaryCardsRenderAndDefaultsStayConsistent(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.State["pendingPage"] = ""
	a.layoutLoaded = true
	a.layout.OverviewCards = []string{"usage", "calendar", "clock", "stats", "notifications"}
	secondary := overviewSecondaryCards60(a.overviewOptions60())
	for _, want := range []string{"clock", "stats", "notifications"} {
		if !containsString(secondary, want) {
			t.Fatalf("secondary overview group dropped %q: %v", want, secondary)
		}
	}
	tt := ui.NewTester(a.View, WindowW60, 5000)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
	tt.Frame()
	for _, want := range []string{"时钟与日历", "使用概况", "通知记录"} {
		if !tt.HasText(want) {
			t.Fatalf("overview card view did not render configured %q card", want)
		}
	}
	a.layoutEdit60 = true
	a.layoutDraft60 = append([]string{}, a.layout.OverviewCards...)
	tt.Frame()
	if err := tt.Click("恢复默认"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if err := tt.Click("保存"); err != nil {
		t.Fatal(err)
	}
	if len(a.layout.OverviewCards) != 2 || a.layout.OverviewCards[0] != "usage" || a.layout.OverviewCards[1] != "calendar" {
		t.Fatalf("overview reset defaults = %v, want [usage calendar]", a.layout.OverviewCards)
	}
	a.layout.OverviewCards = []string{"music", "todos"}
	if got := a.visibleCards60(); len(got) != 2 || got[0] != "usage" || got[1] != "calendar" {
		t.Fatalf("deprecated-only saved layout did not migrate to defaults: %v", got)
	}
}

func TestPendingCalendarRouteAndLegacyStartPageDisplay(t *testing.T) {
	a := islandConsoleApp(t)
	a.State["calendarSync"] = map[string]any{"settings": map[string]any{"enabled": true}}
	a.State["pendingPage"] = "calendar"
	a.State["pendingRequestId"] = float64(7)
	a.applyPendingPage()
	if a.Page != PageCalendar60 {
		t.Fatalf("pendingPage calendar landed on %d", a.Page)
	}
	if got := normalizeCenterStartPageDisplay("todos"); got != "timers" {
		t.Fatalf("legacy todos start page displays as %q", got)
	}
	if got := normalizeCenterStartPageDisplay(""); got != "island" {
		t.Fatalf("missing start page displays as %q", got)
	}
}
