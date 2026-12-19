package ui

import (
	"strings"
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestUnknownSettingReplyShowsPlainChineseAndPreservesDiagnosticDetail(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Connected = true
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)

	a.applyCommandReply("update", map[string]any{"success": false, "message": "unknown setting"}, nil)

	if strings.Contains(a.toast, "unknown setting") {
		t.Fatalf("toast must not expose raw backend error, got %q", a.toast)
	}
	if !strings.Contains(a.toast, "不支持此设置项") {
		t.Fatalf("toast should explain unknown setting in plain Chinese, got %q", a.toast)
	}
	if len(a.errorHistory) == 0 {
		t.Fatal("expected errorHistory entry to be recorded")
	}
	entry := a.errorHistory[0]
	if entry.Detail != "unknown setting" {
		t.Fatalf("expected raw detail preserved, got %q", entry.Detail)
	}

	a.openErrorDrawer()
	tt := ui.NewTester(a.View, 1080, 760)
	tt.Frame()
	if tt.HasText("unknown setting") {
		t.Fatal("raw technical detail should stay collapsed until user expands it")
	}
	if !tt.HasText("技术详情") {
		t.Fatal("error drawer should offer expandable 技术详情 button")
	}
	a.toggleErrorDetail(entry.ID)
	tt.Frame()
	if !tt.HasText("unknown setting") {
		t.Fatal("expanding 技术详情 should reveal raw backend message")
	}
}

func TestShell60CaptionButtonsUseChineseLabelsWithoutNoOpMaximize(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.Connected = true
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	a.Palette.ReducedMotion = true

	tt := ui.NewTester(a.View, 1080, 760)
	tt.Frame()

	for _, want := range []string{"最小化", "关闭"} {
		if _, ok := tt.Access(want); !ok {
			t.Fatalf("missing Chinese window caption label %q", want)
		}
	}
	for _, forbid := range []string{"minimize", "maximize", "close"} {
		if _, ok := tt.Access(forbid); ok {
			t.Fatalf("found untranslated or dead caption button %q", forbid)
		}
	}
}

func TestIslandMotionSpringSlidersCollapsedBehindPresets(t *testing.T) {
	a := newTestApp(t)
	a.Connected = true
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	a.Palette.ReducedMotion = true

	tt := ui.NewTester(func(c *ui.Context) { a.islandTabMotion(c, &a.Palette, 20, 0, 700) }, 760, 1400)
	tt.Frame()

	if !tt.HasText("弹性手感预设") || !tt.HasText("柔和舒缓") || !tt.HasText("标准灵动") || !tt.HasText("轻快跟手") {
		t.Fatal("expected named spring motion presets")
	}
	if tt.HasText("弹簧质量") {
		t.Fatal("raw SpringMass slider should be collapsed by default")
	}

	a.springAdvancedOpen = true
	tt.Frame()
	if !tt.HasText("弹簧质量") || !tt.HasText("弹簧刚度") || !tt.HasText("弹簧阻尼") {
		t.Fatal("expanding advanced section should reveal spring sliders")
	}
}
