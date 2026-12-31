package ui

import (
	"errors"
	"reflect"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"dotisle/settings/widgetdeck"
	"github.com/egoist/mygo/ui"
)

// TestWideWidgetsGalleryEmbedsGlassPanelAndSideToggle 验证宽屏（1000px / 1160px）主栏内嵌折叠光学玻璃面板及右侧检查器联动按钮。
func TestWideWidgetsGalleryEmbedsGlassPanelAndSideToggle(t *testing.T) {
	for _, width := range []float32{1000, 1160} {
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
		var measuredCollapsed, measuredExpanded float32
		clipH = 1600
		tt := ui.NewTester(app.viewDynamic(func() {
			h := app.appleWidgetsGallery(0, 0, width)
			if app.widgetGlassExpanded {
				measuredExpanded = h
			} else {
				measuredCollapsed = h
			}
		}), width, 1600)
		tt.Frame()

		if !tt.HasText("光学玻璃、圆角与桌面网格") {
			t.Fatalf("width=%.0f: expected collapsed glass summary bar in wide mode", width)
		}
		if !tt.HasText("高级精调") {
			t.Fatalf("width=%.0f: expected side inspector toggle button '高级精调'", width)
		}
		if err := tt.Click("高级精调"); err != nil {
			t.Fatalf("width=%.0f: click side toggle: %v", width, err)
		}
		tt.Frame()
		if !app.widgetGlassExpanded {
			t.Fatalf("width=%.0f: expected widgetGlassExpanded=true after clicking side toggle", width)
		}
		if !tt.HasText("收起精调") {
			t.Fatalf("width=%.0f: expected side toggle label to switch to '收起精调'", width)
		}
		for _, want := range []string{"折射强度", "色散强度", "模糊程度", "背景饱和度", "玻璃染色强度", "高光入射角", "全屏/最大化遮挡自动休眠", "玻璃菲涅尔高光描边", "左边距", "上边距", "右边距", "下边距"} {
			if !tt.HasText(want) {
				t.Fatalf("width=%.0f: expanded wide glass panel missing %q", width, want)
			}
		}
		if measuredExpanded <= measuredCollapsed {
			t.Fatalf("width=%.0f: expected expanded totalH (%v) > collapsed totalH (%v)", width, measuredExpanded, measuredCollapsed)
		}
		if err := tt.Click("实时映出背后窗口"); err != nil {
			t.Fatalf("width=%.0f: click live backdrop mode: %v", width, err)
		}
		tt.Frame()
		if lastKey != "DesktopWidgetGlass" || lastVal["backdropMode"] != "live" {
			t.Fatalf("width=%.0f: expected DesktopWidgetGlass live update, got key=%q val=%v", width, lastKey, lastVal)
		}
		if !tt.HasText("实时采样上限") {
			t.Fatalf("width=%.0f: expected liveCaptureFps control in live mode", width)
		}
	}
}

// TestWidgetGlassResetConsistencyAndFontSignature 验证 wg-reset 与 wg-reset-side 载荷完全一致且含 customFontFamily，以及字体变更触发预览缓存签名失效。
func TestWidgetGlassResetConsistencyAndFontSignature(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	app.State["settings"] = map[string]any{
		"DesktopWidgetGlass": map[string]any{
			"backdropMode":     "live",
			"cornerPreset":     "large",
			"widgetTheme":      "macos",
			"customFontFamily": "Maple Mono NF CN",
		},
	}

	// 验证 previewGlassSignature 对所有材质均响应 customFontFamily 变化
	for _, mat := range []string{"solidDark", "solidLight", "colorCard", "liquidGlass", "monetFrost"} {
		sigCustom := app.previewGlassSignature(mat)
		app.State["settings"].(map[string]any)["DesktopWidgetGlass"].(map[string]any)["customFontFamily"] = ""
		sigDefault := app.previewGlassSignature(mat)
		if sigCustom == sigDefault {
			t.Fatalf("material %q: previewGlassSignature did not change when customFontFamily changed", mat)
		}
		app.State["settings"].(map[string]any)["DesktopWidgetGlass"].(map[string]any)["customFontFamily"] = "Maple Mono NF CN"
	}

	var resetPayloads []map[string]any
	app.onCommand = func(name string, value any) {
		if name == "update" {
			if m, ok := value.(map[string]any); ok && m["key"] == "DesktopWidgetGlass" {
				if v, ok := m["value"].(map[string]any); ok {
					cp := map[string]any{}
					for k, val := range v {
						cp[k] = val
					}
					resetPayloads = append(resetPayloads, cp)
				}
			}
		}
	}

	// 1) 触发右侧检查器重置
	clipH = 1400
	tt := ui.NewTester(app.viewDynamic(func() {
		app.appleWidgetsGallery(0, 0, 1000)
	}), 1000, 1400)
	tt.Frame()
	if err := tt.Click("恢复默认"); err != nil {
		t.Fatalf("click wg-reset-side: %v", err)
	}
	tt.Frame()

	// 2) 还原自定义值并展开左区面板触发 wg-reset
	app.State["settings"].(map[string]any)["DesktopWidgetGlass"].(map[string]any)["customFontFamily"] = "JetBrains Mono"
	app.widgetGlassExpanded = true
	app.Refresh()
	tt.Frame()

	app2 := newTestApp(t)
	app2.Palette = BuildPalette(&app2.Prefs, app2.settings(), app2.State)
	app2.widgetGlassExpanded = true
	app2.onCommand = app.onCommand
	tt2 := ui.NewTester(app2.viewDynamic(func() {
		app2.widgetGlassConfigPanel(&app2.Palette, 0, 0, 644)
	}), 644, 600)
	tt2.Frame()
	if err := tt2.Click("恢复默认"); err != nil {
		t.Fatalf("click wg-reset: %v", err)
	}
	tt2.Frame()

	if len(resetPayloads) < 2 {
		t.Fatalf("expected at least 2 reset payloads, got %d", len(resetPayloads))
	}
	sidePayload := resetPayloads[0]
	panelPayload := resetPayloads[len(resetPayloads)-1]
	if !reflect.DeepEqual(sidePayload, panelPayload) {
		t.Fatalf("wg-reset-side and wg-reset payloads diverged:\nside =%#v\npanel=%#v", sidePayload, panelPayload)
	}
	if cf, ok := sidePayload["customFontFamily"]; !ok || cf != "" {
		t.Fatalf("expected customFontFamily=\"\" in reset payload, got %#v (ok=%v)", cf, ok)
	}
}

// TestNarrowModeShowsTopModeBarAndSwitchesToDeckPage 验证窄宽（900px）模式下顶部模式栏可见且可切换至桌搭方案页。
func TestNarrowModeShowsTopModeBarAndSwitchesToDeckPage(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	clipH = 1400
	tt := ui.NewTester(app.viewDynamic(func() {
		app.appleWidgetsGallery(0, 0, 900)
	}), 900, 1400)
	tt.Frame()
	if !tt.HasText("桌搭方案") {
		t.Fatal("expected widgetTopModeBar '桌搭方案' tab in narrow mode (w=900)")
	}
	if err := tt.Click("桌搭方案"); err != nil {
		t.Fatalf("click deck tab in narrow mode: %v", err)
	}
	tt.Frame()
	if app.widgetModeTab != 1 {
		t.Fatalf("expected widgetModeTab=1, got %d", app.widgetModeTab)
	}
	if !tt.HasText("桌搭方案管理（.dotisle-deck）") {
		t.Fatal("expected widgetDeckPage to render in narrow mode")
	}
}

// TestApplyWidgetDeckAtomicPayloadReentrancyAndErrorHandling 验证桌搭原子应用、坐标/锁定/光学参数无损保留、防重入与失败不报成功。
func TestApplyWidgetDeckAtomicPayloadReentrancyAndErrorHandling(t *testing.T) {
	app := newTestApp(t)
	app.Connected = true
	app.State["desktopWidgets"] = []any{
		map[string]any{"id": "w-existing", "kind": "clock"},
	}
	deck := widgetdeck.DeckFile{
		ID:   "custom-deck",
		Name: "双栏效率桌搭",
		Glass: map[string]any{
			"backdropMode": "live",
			"refraction":   0.72,
		},
		Widgets: []widgetdeck.DeckWidgetEntry{
			{
				ID:         "w-existing",
				Kind:       "clock",
				Size:       "medium",
				Material:   "liquidGlass",
				Opacity:    0.92,
				Scale:      1.25,
				Locked:     true,
				HasCoords:  true,
				X:          120,
				Y:          240,
				StackID:    "s1",
				StackOrder: 0,
				Config:     map[string]any{"title": "主时钟"},
			},
		},
	}

	var mu sync.Mutex
	var gotCmd string
	var gotPayload map[string]any
	var calls atomic.Int32
	gate := make(chan struct{})
	done := make(chan struct{}, 2)

	app.onAsyncRequest = func(name string, value any) (map[string]any, error) {
		calls.Add(1)
		mu.Lock()
		gotCmd = name
		gotPayload, _ = value.(map[string]any)
		mu.Unlock()
		<-gate
		return map[string]any{
			"success": true,
			"desktopWidgets": []any{
				map[string]any{"id": "clock-1", "kind": "clock", "x": 120, "y": 240, "locked": true},
			},
			"DesktopWidgetGlass": map[string]any{
				"backdropMode": "live",
				"refraction":   0.72,
			},
		}, nil
	}
	origApply := app.onApplyAsync
	app.onApplyAsync = func(fn func()) {
		if origApply != nil {
			origApply(fn)
		} else {
			fn()
		}
		select {
		case done <- struct{}{}:
		default:
		}
	}

	// 追加模式：传入现有 ID 以去重并重映射 stackId
	app.applyWidgetDeck(deck, false)
	// 防重入：请求进行中再次点击必须被拦截
	app.applyWidgetDeck(deck, false)
	if !app.widgetStudioState().deckApplying {
		t.Fatal("expected deckApplying=true while request is in flight")
	}
	if strings.Contains(app.widgetStudioState().deckStatus, "已追加") {
		t.Fatalf("must not report success before IPC response: %q", app.widgetStudioState().deckStatus)
	}
	close(gate)
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("timed out waiting for applyWidgetDeck completion")
	}

	if calls.Load() != 1 {
		t.Fatalf("expected exactly 1 IPC call due to re-entrancy guard, got %d", calls.Load())
	}
	mu.Lock()
	cmd := gotCmd
	pl := gotPayload
	mu.Unlock()
	if cmd != "widgetDeckApply" {
		t.Fatalf("expected widgetDeckApply command, got %q", cmd)
	}
	if pl["mode"] != "append" {
		t.Fatalf("expected mode=\"append\", got %#v", pl["mode"])
	}
	if _, hasLegacyReplace := pl["replace"]; hasLegacyReplace {
		t.Fatalf("must not send legacy boolean \"replace\" key, got %#v", pl["replace"])
	}
	widgets, _ := pl["widgets"].([]map[string]any)
	if len(widgets) != 1 {
		t.Fatalf("expected 1 widget payload, got %d", len(widgets))
	}
	w0 := widgets[0]
	if w0["id"] == "w-existing" {
		t.Fatalf("expected deduplicated id in append mode, got %v", w0["id"])
	}
	if w0["x"] != 120 || w0["y"] != 240 || w0["locked"] != true {
		t.Fatalf("expected preserved x/y/locked, got %#v", w0)
	}
	if w0["stackId"] == "s1" || w0["stackId"] == "" {
		t.Fatalf("expected remapped stackId, got %v", w0["stackId"])
	}
	if pl["glass"] == nil {
		t.Fatal("expected glass config in widgetDeckApply payload")
	}

	// 替换模式 + 失败场景：确认发出 mode="replace" 且错误返回时严禁报成功
	var replacePayload map[string]any
	app.onAsyncRequest = func(name string, value any) (map[string]any, error) {
		mu.Lock()
		replacePayload, _ = value.(map[string]any)
		mu.Unlock()
		return nil, errors.New("pipe disconnected")
	}
	app.applyWidgetDeck(deck, true)
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("timed out waiting for failed applyWidgetDeck")
	}
	mu.Lock()
	rpl := replacePayload
	mu.Unlock()
	if rpl["mode"] != "replace" {
		t.Fatalf("expected mode=\"replace\", got %#v", rpl["mode"])
	}
	if _, hasLegacyReplace := rpl["replace"]; hasLegacyReplace {
		t.Fatalf("must not send legacy boolean \"replace\" key in replace mode, got %#v", rpl["replace"])
	}
	if !app.widgetStudioState().deckIsErr {
		t.Fatalf("expected deckIsErr=true on IPC failure, status=%q", app.widgetStudioState().deckStatus)
	}
	if strings.Contains(app.widgetStudioState().deckStatus, "已替换") {
		t.Fatalf("must not show success text on failure: %q", app.widgetStudioState().deckStatus)
	}
}

// TestWidgetDeckHeaderMetricsExpandsForLongPath 验证顶部操作卡在长 Windows 路径和窄宽下自动增高无碰撞。
func TestWidgetDeckHeaderMetricsExpandsForLongPath(t *testing.T) {
	_, _, baseH := widgetDeckHeaderMetrics(960, "")
	if baseH < 92 {
		t.Fatalf("expected baseH >= 92, got %v", baseH)
	}
	longPath := `已导出桌搭至：C:\Users\Administrator\AppData\Local\DotIsle\WidgetExports\dotisle-deck-20261230-183045-ultra-long-workspace-layout.dotisle-deck`
	_, statusY, longH := widgetDeckHeaderMetrics(520, longPath)
	if longH <= baseH {
		t.Fatalf("expected long status cardH (%v) > baseH (%v)", longH, baseH)
	}
	if statusY < 58 {
		t.Fatalf("expected statusY (%v) below subtitle without collision", statusY)
	}
}

// TestPersistentInputsKeepFocusAcrossRefreshAndIsolateEditorInstances 验证持久信号与稳定 Key 在重建后保持焦点且切换编辑器实例不串值。
func TestPersistentInputsKeepFocusAcrossRefreshAndIsolateEditorInstances(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)

	// 1) 宽屏组件库搜索框聚焦后触发 a.Refresh() 保持焦点与同一信号指针
	clipH = 900
	tt := ui.NewTester(app.viewDynamic(func() {
		app.appleWidgetsGallery(0, 0, 1000)
	}), 1000, 900)
	tt.Frame()
	sigBefore := app.signals().strSigs["widget-library-search"]
	if sigBefore == nil {
		t.Fatal("expected persistent signal for widget-library-search")
	}
	// 点击宽屏搜索框区域（leftW=684, lx=20, lw=644, searchW=212, searchX=452, ly=54）
	tt.ClickAt(ui.Point{X: 520, Y: 68})
	tt.Frame()
	if active, _ := tt.TextInputActive(); !active {
		t.Fatal("expected wide search box to become active on click")
	}
	app.widgetLibraryState().query = "时钟"
	app.Refresh()
	tt.Frame()
	sigAfter := app.signals().strSigs["widget-library-search"]
	if sigAfter != sigBefore {
		t.Fatal("expected persistent signal pointer to remain identical across rebuild")
	}
	if active, _ := tt.TextInputActive(); !active {
		t.Fatal("expected wide search box to retain focus after a.Refresh() rebuild")
	}

	// 2) 组件编辑器切换不同组件实例时清理旧信号不串值
	app.State["desktopWidgets"] = []any{
		map[string]any{"id": "note-1", "kind": "note", "config": map[string]any{"text": "第一条便签"}},
		map[string]any{"id": "note-2", "kind": "note", "config": map[string]any{"text": "第二条便签"}},
	}
	app.openWidgetEditor("note-1")
	_ = app.namedStringSignal("widget-editor-text-note-1", app.widgetEditor.value)
	if app.signals().strSigs["widget-editor-text-note-1"] == nil {
		t.Fatal("expected signal for note-1")
	}
	app.openWidgetEditor("note-2")
	if _, leaked := app.signals().strSigs["widget-editor-text-note-1"]; leaked {
		t.Fatal("expected note-1 signal to be cleaned up when switching to note-2")
	}
	if app.widgetEditor.value != "第二条便签" {
		t.Fatalf("expected note-2 value, got %q", app.widgetEditor.value)
	}
}
