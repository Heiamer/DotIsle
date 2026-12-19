package ui

import (
	"fmt"
	"testing"

	"github.com/egoist/mygo/ui"
)

func cloneSnapshotMap(src map[string]any) map[string]any {
	dst := make(map[string]any, len(src))
	for k, v := range src {
		dst[k] = v
	}
	return dst
}

func makeFocusTodosFixture(count int) []any {
	todos := make([]any, 0, count)
	for i := 0; i < count; i++ {
		todos = append(todos, map[string]any{
			"id":        fmt.Sprintf("todo-%03d", i),
			"title":     fmt.Sprintf("待办任务 %03d", i),
			"date":      "2026-11-15",
			"time":      fmt.Sprintf("%02d:%02d", 8+(i%12), (i*5)%60),
			"completed": i%5 == 0,
		})
	}
	return todos
}

func makeQuotaFixture(count int) map[string]any {
	catalog := []any{
		map[string]any{"id": "antigravity", "name": "Antigravity", "mode": "local"},
		map[string]any{"id": "codex", "name": "Codex", "mode": "local"},
		map[string]any{"id": "claude", "name": "Claude", "mode": "local"},
		map[string]any{"id": "newapi", "name": "New API", "mode": "relay"},
		map[string]any{"id": "openrouter", "name": "OpenRouter", "mode": "relay"},
		map[string]any{"id": "gemini", "name": "Gemini", "mode": "key"},
		map[string]any{"id": "deepseek", "name": "DeepSeek", "mode": "key"},
	}
	providers := []string{"antigravity", "codex", "claude", "newapi", "openrouter", "gemini", "deepseek"}
	readings := make([]any, 0, count)
	for i := 0; i < count; i++ {
		prov := providers[i%len(providers)]
		readings = append(readings, map[string]any{
			"id":       fmt.Sprintf("reading-%03d", i),
			"provider": prov,
			"name":     fmt.Sprintf("额度来源 %03d", i),
			"plan":     "Pro",
			"status":   "已连接",
			"metrics":  []any{map[string]any{"label": "剩余额度", "value": fmt.Sprintf("%d%%", 100-(i*2)%100)}},
		})
	}
	return map[string]any{
		"settings": map[string]any{"enabled": true, "fiveHour": float64(20), "weekly": float64(10)},
		"catalog":  catalog,
		"readings": readings,
	}
}

func TestFocusCacheReuseAndInvalidation(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageFocus60
	baseState := cloneSnapshotMap(a.State)
	baseState["pendingPage"] = ""
	baseState["today"] = "2026-11-15"
	baseState["now"] = "09:00"
	baseState["todos"] = makeFocusTodosFixture(30)
	a.ApplyPacket(baseState, true, "")

	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	if a.focusCache60.builds != 1 {
		t.Fatalf("expected 1 initial focus cache build, got %d", a.focusCache60.builds)
	}

	// Repeated frames with unchanged data must reuse cache.
	tt.Frame()
	tt.Frame()
	if a.focusCache60.builds != 1 {
		t.Fatalf("expected focus cache reuse across steady frames, got %d builds", a.focusCache60.builds)
	}

	// Incoming packet with only music playback progress changed must not advance todosRev or rebuild cache.
	prevRev := a.todosRev
	musicTick := cloneSnapshotMap(baseState)
	musicTick["todos"] = makeFocusTodosFixture(30) // freshly decoded identical slice
	musicTick["title"] = "Playing Track"
	musicTick["position"] = float64(42.5)
	a.ApplyPacket(musicTick, true, "")
	tt.Frame()
	if a.todosRev != prevRev {
		t.Fatalf("expected todosRev unchanged on music-only packet, got %d -> %d", prevRev, a.todosRev)
	}
	if a.focusCache60.builds != 1 {
		t.Fatalf("expected focus cache reuse on music-only packet, got %d builds", a.focusCache60.builds)
	}

	// Filter change must invalidate.
	a.todoFilter60 = 1
	tt.Frame()
	if a.focusCache60.builds != 2 {
		t.Fatalf("expected cache rebuild after todoFilter60 change, got %d", a.focusCache60.builds)
	}

	// Focus view change must invalidate.
	a.focusView60 = 1
	tt.Frame()
	if a.focusCache60.builds != 3 {
		t.Fatalf("expected cache rebuild after focusView60 change, got %d", a.focusCache60.builds)
	}

	// focusTaskID60 change must invalidate.
	a.focusView60 = 0
	a.todoFilter60 = 0
	tt.Frame()
	buildsBeforeTask := a.focusCache60.builds
	a.focusTaskID60 = "todo-002"
	tt.Frame()
	if a.focusCache60.builds != buildsBeforeTask+1 {
		t.Fatalf("expected cache rebuild after focusTaskID60 change, got %d -> %d", buildsBeforeTask, a.focusCache60.builds)
	}

	// Minute boundary change in snapshot ("now") must invalidate.
	buildsBeforeMinute := a.focusCache60.builds
	minutePacket := cloneSnapshotMap(musicTick)
	minutePacket["now"] = "09:01"
	a.ApplyPacket(minutePacket, true, "")
	tt.Frame()
	if a.focusCache60.builds != buildsBeforeMinute+1 {
		t.Fatalf("expected cache rebuild after minute change, got %d -> %d", buildsBeforeMinute, a.focusCache60.builds)
	}

	// Todos content change must advance todosRev and invalidate.
	buildsBeforeTodos := a.focusCache60.builds
	revBeforeTodos := a.todosRev
	updatedTodos := makeFocusTodosFixture(31)
	todosPacket := cloneSnapshotMap(minutePacket)
	todosPacket["todos"] = updatedTodos
	a.ApplyPacket(todosPacket, true, "")
	tt.Frame()
	if a.todosRev != revBeforeTodos+1 {
		t.Fatalf("expected todosRev to increment on todos change, got %d -> %d", revBeforeTodos, a.todosRev)
	}
	if a.focusCache60.builds != buildsBeforeTodos+1 {
		t.Fatalf("expected cache rebuild after todos change, got %d -> %d", buildsBeforeTodos, a.focusCache60.builds)
	}
}

func TestQuotaCacheReuseInvalidationAndSortStability(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageQuota60
	baseState := cloneSnapshotMap(a.State)
	baseState["pendingPage"] = ""
	baseState["aiQuota"] = makeQuotaFixture(30)
	a.ApplyPacket(baseState, true, "")

	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	if a.quotaCache60.baseBuilds != 1 || a.quotaCache60.filterBuilds != 1 {
		t.Fatalf("expected 1 base and 1 filter build, got base=%d filter=%d", a.quotaCache60.baseBuilds, a.quotaCache60.filterBuilds)
	}

	// Steady frames reuse both base and filtered caches.
	tt.Frame()
	tt.Frame()
	if a.quotaCache60.baseBuilds != 1 || a.quotaCache60.filterBuilds != 1 {
		t.Fatalf("expected quota cache reuse on steady frames, got base=%d filter=%d", a.quotaCache60.baseBuilds, a.quotaCache60.filterBuilds)
	}

	// Music-only packet with identical freshly-decoded aiQuota must not advance aiQuotaRev or rebuild cache.
	prevRev := a.aiQuotaRev
	musicTick := cloneSnapshotMap(baseState)
	musicTick["aiQuota"] = makeQuotaFixture(30)
	musicTick["position"] = float64(19.2)
	a.ApplyPacket(musicTick, true, "")
	tt.Frame()
	if a.aiQuotaRev != prevRev {
		t.Fatalf("expected aiQuotaRev unchanged on music-only packet, got %d -> %d", prevRev, a.aiQuotaRev)
	}
	if a.quotaCache60.baseBuilds != 1 || a.quotaCache60.filterBuilds != 1 {
		t.Fatalf("expected quota cache reuse on music-only packet, got base=%d filter=%d", a.quotaCache60.baseBuilds, a.quotaCache60.filterBuilds)
	}

	// Search query change invalidates filtered cache without rebuilding base catalog index.
	a.quotaSearch60 = "来源 00"
	tt.Frame()
	if a.quotaCache60.baseBuilds != 1 || a.quotaCache60.filterBuilds != 2 {
		t.Fatalf("expected only filter rebuild on search change, got base=%d filter=%d", a.quotaCache60.baseBuilds, a.quotaCache60.filterBuilds)
	}

	// Tab change invalidates filtered cache without rebuilding base catalog index.
	a.quotaSearch60 = ""
	a.quotaTab60 = 2 // relay
	tt.Frame()
	if a.quotaCache60.baseBuilds != 1 || a.quotaCache60.filterBuilds != 3 {
		t.Fatalf("expected only filter rebuild on tab change, got base=%d filter=%d", a.quotaCache60.baseBuilds, a.quotaCache60.filterBuilds)
	}
	for _, row := range a.quotaCache60.filteredRows {
		if row.provider != "newapi" && row.provider != "openrouter" {
			t.Fatalf("unexpected non-relay provider %q in relay tab", row.provider)
		}
	}

	// aiQuota content change advances aiQuotaRev and rebuilds both caches.
	nextState := cloneSnapshotMap(musicTick)
	nextState["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": true},
		"catalog": []any{
			map[string]any{"id": "codex", "name": "Codex", "mode": "local"},
		},
		"readings": []any{
			map[string]any{"id": "tie-a", "provider": "codex", "name": "Alpha", "status": "已连接", "metrics": []any{map[string]any{"value": "50%"}}},
			map[string]any{"id": "high", "provider": "codex", "name": "High", "status": "已连接", "metrics": []any{map[string]any{"value": "90%"}}},
			map[string]any{"id": "tie-b", "provider": "codex", "name": "Beta", "status": "已连接", "metrics": []any{map[string]any{"value": "50%"}}},
			map[string]any{"id": "unknown", "provider": "codex", "name": "Unknown", "status": "等待更新"},
		},
	}
	a.quotaTab60 = 0
	a.ApplyPacket(nextState, true, "")
	tt.Frame()
	if a.aiQuotaRev != prevRev+1 {
		t.Fatalf("expected aiQuotaRev increment, got %d -> %d", prevRev, a.aiQuotaRev)
	}
	if a.quotaCache60.baseBuilds != 2 {
		t.Fatalf("expected base cache rebuild on aiQuota change, got %d", a.quotaCache60.baseBuilds)
	}
	// Verify descending percent sort and stable tie-breaking (Alpha before Beta, Unknown last).
	gotNames := make([]string, len(a.quotaCache60.filteredRows))
	for i, r := range a.quotaCache60.filteredRows {
		gotNames[i] = r.name
	}
	wantNames := []string{"High", "Alpha", "Beta", "Unknown"}
	for i := range wantNames {
		if len(gotNames) != len(wantNames) || gotNames[i] != wantNames[i] {
			t.Fatalf("unexpected sorted order: got %v, want %v", gotNames, wantNames)
		}
	}
}

func TestSortTodosByTime60Stable(t *testing.T) {
	items := []goTodo{
		{ID: "b2", Date: "2026-11-16", Time: "09:00"},
		{ID: "a1", Date: "2026-11-15", Time: "10:00"},
		{ID: "a2", Date: "2026-11-15", Time: "10:00"},
		{ID: "a0", Date: "2026-11-15", Time: "08:00"},
	}
	sortTodosByTime60(items)
	want := []string{"a0", "a1", "a2", "b2"}
	for i, id := range want {
		if items[i].ID != id {
			t.Fatalf("sortTodosByTime60 order mismatch at %d: got %q, want %q", i, items[i].ID, id)
		}
	}
}

func TestFocusViewportCullingPreservesScrollBounds(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageFocus60
	state := cloneSnapshotMap(a.State)
	state["pendingPage"] = ""
	state["today"] = "2026-11-15"
	state["now"] = "09:00"
	// 100 incomplete todos -> 1 active ("进行中") + 99 pending ("待完成")
	todos := make([]any, 0, 100)
	for i := 0; i < 100; i++ {
		todos = append(todos, map[string]any{
			"id":        fmt.Sprintf("item-%03d", i),
			"title":     fmt.Sprintf("焦点待办 %03d", i),
			"date":      "2026-11-15",
			"time":      "18:00",
			"completed": false,
		})
	}
	state["todos"] = todos
	a.ApplyPacket(state, true, "")

	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	tt.Frame()

	// Exact total height: 2 groups * (28 header + 8 gap) + 100 rows * 48 = 72 + 4800 = 4872.
	const wantTotalH = float32(4872)
	if a.focusCache60.totalH != wantTotalH {
		t.Fatalf("expected focus totalH=%.0f, got %.1f", wantTotalH, a.focusCache60.totalH)
	}
	// Top items must be rendered; bottom item must be culled.
	if _, ok := tt.Find("待办：焦点待办 000"); !ok {
		t.Fatal("expected top todo row to be visible")
	}
	if !tt.HasText("焦点待办 001") {
		t.Fatal("expected second todo row to be visible")
	}
	if _, ok := tt.Find("待办：焦点待办 099"); ok {
		t.Fatal("expected off-screen bottom todo row to be culled at scrollY=0")
	}

	// Scroll to the bottom of the todo list; bottom row becomes visible and top rows are culled.
	a.Scroll[11].Y = wantTotalH - 400
	tt.Frame()
	if _, ok := tt.Find("待办：焦点待办 099"); !ok {
		t.Fatal("expected bottom todo row to be visible after scrolling down")
	}
	if _, ok := tt.Find("待办：焦点待办 000"); ok {
		t.Fatal("expected top todo row button to be culled after scrolling to bottom")
	}
	if tt.HasText("焦点待办 001") {
		t.Fatal("expected second todo row to be culled after scrolling to bottom")
	}
}

func TestQuotaViewportCullingPreservesScrollBounds(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageQuota60
	state := cloneSnapshotMap(a.State)
	state["pendingPage"] = ""
	state["aiQuota"] = makeQuotaFixture(50)
	a.ApplyPacket(state, true, "")

	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	tt.Frame()

	// Exact contentH: tableY(46) + tableH(115 + 50*52 = 2715) + page padding(20) = 2781.
	const wantContentH = float32(46 + 115 + 50*52 + 20)
	if a.contentH[PageQuota60] != wantContentH {
		t.Fatalf("expected PageQuota60 contentH=%.0f, got %.1f", wantContentH, a.contentH[PageQuota60])
	}

	// Top sorted reading (highest percent) is rendered; last sorted reading is culled at scrollY=0.
	firstName := a.quotaCache60.filteredRows[0].name
	lastName := a.quotaCache60.filteredRows[len(a.quotaCache60.filteredRows)-1].name
	if !tt.HasText(firstName) {
		t.Fatalf("expected first quota row %q to be visible", firstName)
	}
	if tt.HasText(lastName) {
		t.Fatalf("expected off-screen last quota row %q to be culled at scrollY=0", lastName)
	}

	// Scroll to the bottom: last row becomes visible, first row is culled.
	a.Scroll[PageQuota60].Y = wantContentH - float32(clipH)
	tt.Frame()
	if !tt.HasText(lastName) {
		t.Fatalf("expected last quota row %q to be visible after scrolling down", lastName)
	}
	if tt.HasText(firstName) {
		t.Fatalf("expected first quota row %q to be culled after scrolling to bottom", firstName)
	}
}
