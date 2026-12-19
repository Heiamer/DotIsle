package ui

import (
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func applyTestApp60(t *testing.T) *App {
	t.Helper()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": false, "fiveHour": float64(20), "weekly": float64(10), "relayCurrency": "USD"},
	}
	return a
}

func TestIslandInstantApplyAndOneStepUndo(t *testing.T) {
	a := applyTestApp60(t)
	var writes []islandNativeUpdate60
	a.onCommand = func(name string, value any) {
		if name == "update" {
			p := value.(map[string]any)
			writes = append(writes, islandNativeUpdate60{key: p["key"].(string), value: p["value"]})
		}
	}

	a.commitIslandSetting60("HideIslandWhenFullscreen", false)
	if len(writes) != 1 || writes[0].key != "HideIslandWhenFullscreen" || writes[0].value != false {
		t.Fatalf("expected immediate pushNative for HideIslandWhenFullscreen=false, got %#v", writes)
	}
	if a.readIslandNative60().hideFullscreen {
		t.Fatal("optimistic live state did not update immediately")
	}
	if a.islandUndo60 == nil {
		t.Fatal("undo snapshot must be recorded after commit")
	}

	a.undoIsland60()
	if len(writes) != 2 || writes[1].key != "HideIslandWhenFullscreen" || writes[1].value != true {
		t.Fatalf("undo did not restore previous value: %#v", writes)
	}
	if !a.readIslandNative60().hideFullscreen {
		t.Fatal("optimistic state not restored after undo")
	}
	if a.islandUndo60 != nil {
		t.Fatal("one-step undo must clear after executing")
	}
}

func TestIslandSliderDebounceCoalescesDragAndFlushesOnRelease(t *testing.T) {
	a := applyTestApp60(t)
	var writes []float64
	a.onCommand = func(name string, value any) {
		if name == "update" {
			p := value.(map[string]any)
			if p["key"] == "IslandTopGap" {
				writes = append(writes, p["value"].(float64))
			}
		}
	}

	a.commitIslandSlider60("IslandTopGap", 8, false)
	a.commitIslandSlider60("IslandTopGap", 14, false)
	a.commitIslandSlider60("IslandTopGap", 20, false)
	if len(writes) != 0 {
		t.Fatalf("rapid drag ticks should be debounced, got immediate writes %v", writes)
	}
	a.commitIslandSlider60("IslandTopGap", 20, true)
	if len(writes) != 1 || writes[0] != 20 {
		t.Fatalf("release must flush final value immediately, got %v", writes)
	}
	time.Sleep(islandSliderDebounceDelay + 30*time.Millisecond)
	if len(writes) != 1 {
		t.Fatalf("cancelled debounce timer should not fire after release, got %v", writes)
	}

	// Undo restores the pre-drag baseline (3), not an intermediate drag value.
	a.undoIsland60()
	if len(writes) != 2 || writes[1] != 3 {
		t.Fatalf("undo after drag should restore baseline 3, got %v", writes)
	}
}

func TestIslandQuotaInstantCommitAndSnapshotGuard(t *testing.T) {
	a := applyTestApp60(t)
	a.State["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": false, "fiveHour": float64(42), "weekly": float64(17), "relayCurrency": "CNY"},
	}
	var configured map[string]any
	a.onCommand = func(name string, value any) {
		if name == "aiQuotaConfigure" {
			configured = value.(map[string]any)
		}
	}
	a.commitIslandQuota60(true)
	if configured == nil || configured["enabled"] != true || configured["fiveHour"] != 42 || configured["weekly"] != 17 || configured["relayCurrency"] != "CNY" {
		t.Fatalf("quota commit did not preserve thresholds/currency: %#v", configured)
	}
	a.undoIsland60()
	if configured["enabled"] != false {
		t.Fatalf("undo did not restore quota enabled=false: %#v", configured)
	}

	// Missing snapshot must block commit without sending.
	delete(a.State, "aiQuota")
	configured = nil
	a.commitIslandQuota60(true)
	if configured != nil {
		t.Fatal("quota commit without snapshot must be blocked")
	}
	if !strings.Contains(a.toast, "缺少当前设置快照") {
		t.Fatalf("unexpected toast: %q", a.toast)
	}
}

func TestIslandResetDefaultsCanBeUndone(t *testing.T) {
	a := applyTestApp60(t)
	a.settings()["IslandTopGap"] = 18.0
	a.settings()["HideIslandWhenFullscreen"] = false
	a.settings()["ClipboardEnabled"] = false
	sent := map[string]any{}
	a.onCommand = func(name string, value any) {
		if name == "update" {
			p := value.(map[string]any)
			sent[p["key"].(string)] = p["value"]
		}
	}
	a.resetIslandDefaults60()
	if sent["IslandTopGap"] != 3.0 || sent["HideIslandWhenFullscreen"] != true || sent["MotionRadius"] != 38.0 || sent["ClipboardEnabled"] != true {
		t.Fatalf("reset defaults did not commit expected values: %#v", sent)
	}
	a.undoIsland60()
	if sent["IslandTopGap"] != 18.0 || sent["HideIslandWhenFullscreen"] != false || sent["ClipboardEnabled"] != false {
		t.Fatalf("undo after reset did not restore previous values: %#v", sent)
	}
}

func TestIslandHeaderHasUndoAndResetWithoutApply(t *testing.T) {
	RegisterFonts()
	a := applyTestApp60(t)
	a.State["pendingPage"] = ""
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	if tt.HasText("应用更改") || tt.HasText("应用中…") {
		t.Fatalf("PageIsland60 must not render 应用更改 button: %v", tt.Texts())
	}
	for _, want := range []string{"灵动岛实时预览", "撤销", "重置默认", "概览与模块", "外观与材质", "交互与常驻", "动效与高级"} {
		if !tt.HasText(want) {
			t.Fatalf("PageIsland60 missing %q in %v", want, tt.Texts())
		}
	}
	// Verify music and focus have no preview-only switches.
	if _, found := tt.AccessByRole(ui.RoleSwitch, "音乐与歌词"); found {
		t.Fatal("music must not render a preview-only toggle switch")
	}
	if _, found := tt.AccessByRole(ui.RoleSwitch, "专注与计时"); found {
		t.Fatal("focus must not render a preview-only toggle switch")
	}
	for _, nativeMod := range []string{"设备连接与电量", "验证码与消息", "AI 额度监控", "剪贴板历史"} {
		if _, found := tt.AccessByRole(ui.RoleSwitch, nativeMod); !found {
			t.Fatalf("native module toggle %q missing", nativeMod)
		}
	}
}

func TestIslandMotionPhysicsCollapsedByDefaultAndNoMiniCopy(t *testing.T) {
	RegisterFonts()
	a := applyTestApp60(t)
	a.State["pendingPage"] = ""
	a.openIslandSection60(islandSectionMotion)
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	if !tt.HasText("高级物理参数") {
		t.Fatal("motion section missing 高级物理参数 disclosure")
	}
	if tt.HasText("弹簧刚度") || tt.HasText("弹簧阻尼") {
		t.Fatal("raw physics knobs must be collapsed by default")
	}
	if tt.HasText("Mini") {
		t.Fatal("retired Mini copy must not appear in motion section")
	}
	tt.Frame()
	tt.Scroll(float32(WindowW60)/2, 500, 0, 800)
	tt.Frame()
	tt.Advance(400 * time.Millisecond)
	tt.Frame()
	if err := tt.Click("高级物理参数"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if !a.islandPhysicsExpanded {
		t.Fatal("clicking 高级物理参数 did not expand disclosure")
	}
}

func TestIslandMoveModuleCommitsImmediately(t *testing.T) {
	a := applyTestApp60(t)
	var committed []string
	a.onCommand = func(name string, value any) {
		if name == "update" {
			p := value.(map[string]any)
			if p["key"] == "IslandModuleOrder" {
				committed, _ = p["value"].([]string)
			}
		}
	}
	a.moveIslandModule60(0, 2)
	want := []string{"devices", "verification", "music", "focus", "quota", "clipboard"}
	if !slices.Equal(committed, want) {
		t.Fatalf("IslandModuleOrder = %v, want %v", committed, want)
	}
}
