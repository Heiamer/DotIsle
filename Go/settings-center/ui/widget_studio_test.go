package ui

import (
	"os"
	"path/filepath"
	"strings"
	"testing"

	"dotisle/settings/localapi"
	"dotisle/settings/widgetdeck"
	"github.com/egoist/mygo/ui"
)

func TestApplyWidgetDeckModesAndBoundaries(t *testing.T) {
	type cmdCall struct {
		action  string
		payload map[string]any
	}
	var calls []cmdCall

	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	app.onCommand = func(action string, value any) {
		payload, _ := value.(map[string]any)
		calls = append(calls, cmdCall{action: action, payload: payload})
	}

	deck := widgetdeck.DeckFile{
		Format:        widgetdeck.DeckFormat,
		SchemaVersion: widgetdeck.CurrentSchemaVer,
		ID:            "focus-minimal",
		Name:          "极简专注桌搭",
		Widgets: []widgetdeck.DeckWidgetEntry{
			{
				ID:         "w-clock",
				Kind:       "clock",
				Size:       "small",
				Material:   "colorCard",
				Opacity:    0.92,
				Scale:      1.1,
				HasCoords:  true,
				X:          120,
				Y:          88,
				Locked:     true,
				StackID:    "grp-1",
				StackOrder: 0,
				Config:     map[string]any{"cardColor": "#7E4A9E"},
			},
			{
				ID:         "w-weather",
				Kind:       "weather",
				Size:       "medium",
				Material:   "liquidGlass",
				Opacity:    0.95,
				Scale:      1.0,
				HasCoords:  true,
				X:          320,
				Y:          88,
				Locked:     false,
				StackID:    "grp-1",
				StackOrder: 1,
			},
		},
	}

	// 1) 断开连接时不得下发任何 IPC 命令
	app.Connected = false
	app.applyWidgetDeck(deck, true)
	if len(calls) != 0 {
		t.Fatalf("disconnected applyWidgetDeck emitted %d commands, want 0", len(calls))
	}

	// 2) 空桌搭应拦截并标记错误状态
	app.Connected = true
	app.applyWidgetDeck(widgetdeck.DeckFile{ID: "empty", Name: "空桌搭"}, false)
	if len(calls) != 0 || !app.widgetStudioState().deckIsErr {
		t.Fatalf("empty deck should error without sending commands: calls=%d err=%v", len(calls), app.widgetStudioState().deckIsErr)
	}

	// 3) 替换模式：先移除旧组件，再保留坐标、锁定状态与规范化材质下发 widgetAdd
	app.State = map[string]any{
		"desktopWidgets": []any{
			map[string]any{"id": "old-1", "kind": "note"},
		},
	}
	app.applyWidgetDeck(deck, true)
	if len(calls) != 3 {
		t.Fatalf("replace mode emitted %d commands, want 3 (1 remove + 2 add)", len(calls))
	}
	if calls[0].action != "widgetRemove" || calls[0].payload["id"] != "old-1" {
		t.Fatalf("first command = %+v, want widgetRemove old-1", calls[0])
	}
	add0 := calls[1].payload
	if calls[1].action != "widgetAdd" || add0["x"] != 120 || add0["y"] != 88 || add0["locked"] != true {
		t.Fatalf("replace add[0] lost coords or locked state: %+v", add0)
	}
	if cfg, _ := add0["config"].(map[string]any); cfg == nil || cfg["cardColor"] != "#7E4A9E" {
		t.Fatalf("replace add[0] lost config.cardColor: %+v", add0)
	}
	firstStack, _ := add0["stackId"].(string)
	if firstStack == "" || firstStack != calls[2].payload["stackId"] {
		t.Fatalf("replace stack members should share remapped stackId: %v vs %v", firstStack, calls[2].payload["stackId"])
	}

	// 4) 追加模式与同桌搭重复追加：不得冲突 ID，不得串组至已有 stackId
	calls = nil
	app.State["desktopWidgets"] = []any{
		map[string]any{"id": "w-clock", "kind": "clock", "stackId": firstStack},
		map[string]any{"id": "w-weather", "kind": "weather", "stackId": firstStack},
	}
	app.applyWidgetDeck(deck, false)
	if len(calls) != 2 {
		t.Fatalf("append mode emitted %d commands, want 2", len(calls))
	}
	if calls[0].payload["id"] == "w-clock" {
		t.Fatalf("append should remap colliding widget id, got %v", calls[0].payload["id"])
	}
	secondStack, _ := calls[0].payload["stackId"].(string)
	if secondStack == "" || secondStack == firstStack {
		t.Fatalf("repeated append stackId = %q collided with existing %q", secondStack, firstStack)
	}
	if secondStack != calls[1].payload["stackId"] {
		t.Fatalf("repeated append stack members diverged: %q vs %v", secondStack, calls[1].payload["stackId"])
	}
	if calls[0].payload["x"] != 120 || calls[0].payload["y"] != 88 || calls[0].payload["locked"] != true {
		t.Fatalf("append mode lost coords or locked state: %+v", calls[0].payload)
	}
}

func TestExportCurrentDeckAndCorruptedDeckValidation(t *testing.T) {
	app := newTestApp(t)
	app.Data = t.TempDir()
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)

	// 1) 无小组件导出应报错并设置 deckIsErr
	app.State = map[string]any{"desktopWidgets": []any{}}
	app.exportCurrentDeck()
	if !app.widgetStudioState().deckIsErr {
		t.Fatalf("expected exportCurrentDeck with empty desktopWidgets to set deckIsErr")
	}

	// 2) 含真实小组件导出应生成合法 .dotisle-deck 文件并可通过 ParseAndValidateDeck
	app.State = map[string]any{
		"desktopWidgets": []any{
			map[string]any{
				"id":       "w-exp-1",
				"kind":     "clock",
				"size":     "small",
				"material": "liquidGlass",
				"opacity":  0.95,
				"scale":    1.0,
				"x":        64.0,
				"y":        96.0,
				"locked":   true,
			},
		},
		"settings": map[string]any{
			"DesktopWidgetGlass": map[string]any{"widgetTheme": "macos"},
		},
	}
	app.exportCurrentDeck()
	st := app.widgetStudioState()
	if st.deckIsErr || !strings.Contains(st.deckStatus, "已导出桌搭至：") {
		t.Fatalf("exportCurrentDeck failed: err=%v status=%q", st.deckIsErr, st.deckStatus)
	}
	matches, err := filepath.Glob(filepath.Join(app.Data, "WidgetExports", "*.dotisle-deck"))
	if err != nil || len(matches) != 1 {
		t.Fatalf("expected 1 exported .dotisle-deck file, got %v (err=%v)", matches, err)
	}
	raw, err := os.ReadFile(matches[0])
	if err != nil {
		t.Fatalf("read exported deck: %v", err)
	}
	parsed, err := widgetdeck.ParseAndValidateDeck(raw)
	if err != nil || len(parsed.Widgets) != 1 {
		t.Fatalf("exported deck failed ParseAndValidateDeck: err=%v parsed=%+v", err, parsed)
	}

	// 3) 损坏 .dotisle-deck 文件必须被校验拦截
	corruptedPath := filepath.Join(app.Data, "corrupted.dotisle-deck")
	if err := os.WriteFile(corruptedPath, []byte("{corrupted-deck"), 0o644); err != nil {
		t.Fatalf("write corrupted deck: %v", err)
	}
	badRaw, err := os.ReadFile(corruptedPath)
	if err != nil {
		t.Fatalf("read corrupted deck: %v", err)
	}
	if _, err := widgetdeck.ParseAndValidateDeck(badRaw); err == nil {
		t.Fatalf("expected ParseAndValidateDeck to reject corrupted deck file")
	}
}

func TestWidgetTopModeBarDeckPageAndPendingRouteHeadless(t *testing.T) {
	var commands []string
	app := newTestApp(t)
	app.Connected = true
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	app.onCommand = func(action string, _ any) {
		commands = append(commands, action)
	}

	// 1) 验证 PendingPageWidgetDecks 路由直接打开 PageWidgets 且切到桌搭方案页签（widgetModeTab == 1）
	if target, ok := localapi.ResolvePendingPage("widgetDecks"); !ok || target != localapi.PendingPageWidgetDecks {
		t.Fatalf("ResolvePendingPage(widgetDecks) = (%q, %v), want (%q, true)", target, ok, localapi.PendingPageWidgetDecks)
	}
	app.State = map[string]any{
		"pendingPage":      localapi.PendingPageWidgetDecks,
		"pendingRequestId": float64(7),
	}
	app.applyPendingPage()
	if app.Page != PageWidgets || app.widgetModeTab != 1 {
		t.Fatalf("after PendingPageWidgetDecks: page=%v tab=%d, want PageWidgets & tab=1", app.Page, app.widgetModeTab)
	}

	// 2) 无头渲染 widgetTopModeBar + widgetDeckPage，校验官方桌搭与顶层速览命令
	tt := ui.NewTester(app.viewDynamic(func() {
		tok := theme60(&app.Palette)
		nextY := app.widgetTopModeBar(&tok, 0, 0, 1180)
		app.widgetDeckPage(&tok, 0, nextY, 1180)
	}), 1180, 900)
	tt.Frame()
	if !tt.HasText("桌搭方案管理（.dotisle-deck）") || !tt.HasText("官方精选桌搭") {
		t.Fatalf("widgetDeckPage did not render expected headings")
	}
	if tt.HasText("点屿组件工坊 (AI)") {
		t.Fatalf("AI studio tab must remain hidden while enableWidgetStudioAI=false")
	}
	if err := tt.Click("顶层速览小组件"); err != nil {
		t.Fatalf("failed to click 顶层速览小组件 button: %v", err)
	}
	tt.Frame()
	foundPeek := false
	for _, c := range commands {
		if c == "widgetPeekToggle" {
			foundPeek = true
		}
	}
	if !foundPeek {
		t.Fatalf("clicking 顶层速览小组件 did not emit widgetPeekToggle, got %v", commands)
	}

	// 3) 点击顶部模式栏「组件库」切回 widgetModeTab == 0
	if err := tt.Click("组件库"); err != nil {
		t.Fatalf("failed to click 组件库 tab: %v", err)
	}
	tt.Frame()
	if app.widgetModeTab != 0 {
		t.Fatalf("widgetModeTab = %d after clicking 组件库, want 0", app.widgetModeTab)
	}
}
