package ui

import (
	"io/fs"
	"strings"
	"testing"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// TestCOUI17ControlIconsParseAndRender 验证全部 48 个 COUI 17 控制中心 SVG 图标与自绘系统图标均能解析且渲染出真实可见像素（杜绝空白/缺失图标）。
func TestCOUI17ControlIconsParseAndRender(t *testing.T) {
	entries, err := fs.ReadDir(controlIcons, "assets/icons")
	if err != nil {
		t.Fatal(err)
	}
	if len(entries) < 46 {
		t.Fatalf("控制中心 SVG 图标数量不足: got %d", len(entries))
	}
	var blank []string
	for _, entry := range entries {
		if entry.IsDir() || !strings.HasSuffix(entry.Name(), ".svg") {
			continue
		}
		name := strings.TrimSuffix(entry.Name(), ".svg")
		if Symbol(name) == nil {
			t.Fatalf("COUI 17 SVG 图标解析失败: %s", name)
		}
		// 逐个图标单独渲染并校验可见像素数，彻底拦截 stroke-only 或不兼容语法导致的隐形图标
		tt := ui.NewTester(func() {
			ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(32), s.Height(32), s.Background(Col(0xFFFFFF)))
			Icon(name, 4, 4, 24, 0x000000)
		}, 32, 32)
		tt.Frame()
		img := tt.Image()
		darkPixels := 0
		for y := 0; y < 32; y++ {
			for x := 0; x < 32; x++ {
				r, g, b, _ := img.At(x, y).RGBA()
				if r < 0xF000 || g < 0xF000 || b < 0xF000 {
					darkPixels++
				}
			}
		}
		if darkPixels < 8 {
			blank = append(blank, name)
		}
	}
	if len(blank) > 0 {
		t.Fatalf("以下 %d 个图标渲染为空白/缺失像素: %s", len(blank), strings.Join(blank, ", "))
	}

	custom := []string{"overview", "island", "plus", "mail", "water", "stand"}
	for _, name := range custom {
		tt := ui.NewTester(func() {
			ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(32), s.Height(32), s.Background(Col(0xFFFFFF)))
			icon60(name, 4, 4, 24, 0x000000)
		}, 32, 32)
		tt.Frame()
		img := tt.Image()
		darkPixels := 0
		for y := 0; y < 32; y++ {
			for x := 0; x < 32; x++ {
				r, g, b, _ := img.At(x, y).RGBA()
				if r < 0xF000 || g < 0xF000 || b < 0xF000 {
					darkPixels++
				}
			}
		}
		if darkPixels < 8 {
			t.Fatalf("icon60(%s) 渲染为空白/缺失像素", name)
		}
	}

	// 确认 AI 厂商 logo 图集依然完整可读（未受影响）
	if len(quotaLogos()) == 0 {
		t.Fatal("AI 厂商图标集不应受到影响")
	}
}
