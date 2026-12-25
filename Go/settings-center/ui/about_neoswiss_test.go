package ui

import (
	"image/png"
	"os"
	"path/filepath"
	"testing"

	"github.com/egoist/mygo/ui"
)

// TestAboutNeoSwissLayoutAndInteractions 验证 Neo-Swiss × Kimi 字符矩阵版关于页的完整交互、动画与双列/窄屏布局。
func TestAboutNeoSwissLayoutAndInteractions(t *testing.T) {
	a := newTestApp(t)
	a.Connected = true
	a.State["version"] = "5.6.3"
	a.State["bundleVersion"] = "5.6.3"
	a.State["updateChannel"] = "stable"
	a.State["updateSource"] = "gitcode"
	a.State["softwareUpdate"] = map[string]any{"phase": "idle", "message": "检查此渠道可用的新版本"}
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	a.Palette.ReducedMotion = false

	var commands []string
	a.onCommand = func(name string, value any) {
		if s, ok := value.(string); ok {
			commands = append(commands, name+":"+s)
		} else {
			commands = append(commands, name)
		}
	}

	tt := ui.NewTester(func() {
		st := a.signals()
		ui.Dynamic(func() {
			_ = st.rev.Get()
			st.building = true
			defer func() { st.building = false }()
			a.aboutBody(&a.Palette, 20, 16, 860)
		})
	}, 900, 700)
	tt.Frame()
	tt.Frame()

	// 核心无障碍节点必须存在，且不可包含 GITEE 或 Kimi 选择框
	for _, label := range []string{
		"关于点屿品牌卡片",
		"DotIsle 字符矩阵动画",
		"更新checkUpdate",
		"查看本版更新内容",
		"更新渠道正式版",
		"更新渠道测试版",
		"GITCODE",
		"GITHUB",
		"自动检查更新",
		"重播开屏动画",
	} {
		if _, ok := tt.AccessNamed(label); !ok {
			t.Fatalf("缺少关于页核心控件: %s", label)
		}
	}
	if _, ok := tt.AccessNamed("GITEE"); ok {
		t.Fatal("GITEE 不应暴露在关于页 UI 中")
	}
	if tt.HasText("Kimi K") || tt.HasText("DotIsle D") || tt.HasText("纯几何") {
		t.Fatal("字符矩阵动画内不应显示任何选择框或 Kimi 文案")
	}

	// 1. 点击检查更新与切换测试版渠道
	if err := tt.Click("更新checkUpdate"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if err := tt.Click("更新渠道测试版"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if len(commands) != 2 || commands[0] != "checkUpdate" || commands[1] != "updateChannel:beta" {
		t.Fatalf("命令派发不符预期: %v", commands)
	}

	// 2. 点击重播开屏动画
	a.signaturePending = false
	if err := tt.Click("重播开屏动画"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if !a.signaturePending {
		t.Fatal("点击重播开屏动画应置位 signaturePending")
	}

	// 3. 下载中与就绪态动态进度验证（含窄屏自适应）
	a.State["softwareUpdate"] = map[string]any{
		"phase":         "downloading",
		"version":       "5.6.4",
		"receivedBytes": float64(18 * 1048576),
		"totalBytes":    float64(36 * 1048576),
	}
	a.Refresh()
	tt.Frame()
	if !tt.HasText("下载中") {
		t.Fatal("下载阶段应展示下载中状态胶囊")
	}

	narrow := ui.NewTester(func() { a.aboutBody(&a.Palette, 16, 16, 480) }, 520, 960)
	narrow.Frame()
	if _, ok := narrow.AccessNamed("DotIsle 字符矩阵动画"); !ok {
		t.Fatal("窄屏模式下字符矩阵卡片缺失")
	}
}

// TestAboutNeoSwissVisualCapture 导出深/浅双主题关于页真实渲染图，供视觉自审。
func TestAboutNeoSwissVisualCapture(t *testing.T) {
	outDir := os.Getenv("DOTISLE_ABOUT_CAPTURE")
	if outDir == "" {
		t.Skip("仅在显式指定 DOTISLE_ABOUT_CAPTURE 时导出截图")
	}
	RegisterFonts()
	if err := os.MkdirAll(outDir, 0755); err != nil {
		t.Fatal(err)
	}
	for _, tc := range []struct {
		name  string
		theme string
		dark  bool
	}{
		{"about-neoswiss-light.png", "Light", false},
		{"about-neoswiss-dark.png", "Dark", true},
	} {
		a := newTestApp(t)
		a.Connected = true
		a.Page = PageSettings
		a.SettingsTab = 3
		a.Prefs.Dark = tc.dark
		a.settings()["SettingsTheme"] = tc.theme
		a.settings()["ReduceMotionEnabled"] = true
		a.State["version"] = "5.6.3"
		a.State["bundleVersion"] = "5.6.3"
		a.State["updateChannel"] = "stable"
		a.State["updateSource"] = "gitcode"
		a.State["softwareUpdate"] = map[string]any{"phase": "idle", "message": "检查此渠道可用的新版本"}
		tt := ui.NewTester(a.View, 1020, 740)
		tt.Frame()
		tt.Frame()
		f, err := os.Create(filepath.Join(outDir, tc.name))
		if err != nil {
			t.Fatal(err)
		}
		err = png.Encode(f, tt.Image())
		f.Close()
		if err != nil {
			t.Fatal(err)
		}
	}
}
