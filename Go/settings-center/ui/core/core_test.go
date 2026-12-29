package core

import (
	"fmt"
	"math"
	"strings"
	"testing"
)

func TestDialogDismissGuard(t *testing.T) {
	t.Run("重复关闭只触发一次回调且幂等", func(t *testing.T) {
		calls := 0
		g := NewDialogDismissGuard(nil, func() { calls++ })
		if !g.Open() {
			t.Fatal("新创建的 DialogDismissGuard 初始应处于打开状态")
		}
		if !g.Dismiss() {
			t.Fatal("首次 Dismiss 应成功")
		}
		if g.Open() {
			t.Fatal("Dismiss 后 Open 应为 false")
		}
		if g.Dismiss() {
			t.Fatal("重复 Dismiss 应返回 false")
		}
		if calls != 1 {
			t.Fatalf("onDismiss 应仅调用 1 次，实际 %d 次", calls)
		}
	})

	t.Run("canDismiss 返回 false 时拦截关闭，解除锁定后允许关闭", func(t *testing.T) {
		pending := true
		calls := 0
		g := NewDialogDismissGuard(func() bool { return !pending }, func() { calls++ })

		if g.Dismiss() {
			t.Fatal("pending=true 时不应允许关闭")
		}
		if !g.Open() || calls != 0 {
			t.Fatalf("拦截后应保持打开且不触发回调，open=%v calls=%d", g.Open(), calls)
		}

		pending = false
		if !g.Dismiss() {
			t.Fatal("pending=false 后应允许关闭")
		}
		if g.Open() || calls != 1 {
			t.Fatalf("关闭后状态异常，open=%v calls=%d", g.Open(), calls)
		}
	})
}

func TestSliderLogicAndClickGuardBypass(t *testing.T) {
	t.Run("ComputeSliderVisualMetrics 边界与按压态几何", func(t *testing.T) {
		m0 := ComputeSliderVisualMetrics(200, 4, -0.5, false)
		m1 := ComputeSliderVisualMetrics(200, 4, 1.5, true)
		if m0.FillWidth != 4 || m1.FillWidth != 200 {
			t.Fatalf("轨道填充宽度钳位错误: m0=%+v m1=%+v", m0, m1)
		}
		if m1.DotSize != 16 || m0.DotSize != 14 {
			t.Fatalf("按压态旋钮尺寸应为 16、常态应为 14: m0=%+v m1=%+v", m0, m1)
		}
		if m1.KnobX <= m0.KnobX {
			t.Fatalf("1.0 位置的旋钮坐标应大于 0.0: m0=%+v m1=%+v", m0, m1)
		}
	})

	t.Run("LeafFraction 与 RoundSliderCommit 精度", func(t *testing.T) {
		if got := LeafFraction(50, 0, 100); math.Abs(got-0.5) > 1e-6 {
			t.Fatalf("LeafFraction(50, 0, 100) = %v, want 0.5", got)
		}
		if got := LeafFraction(50, 100, 100); got != 0 {
			t.Fatalf("退化区间应返回 0，实际 %v", got)
		}
		if got := RoundSliderCommit(0.3333, 0, 100); got != 33 {
			t.Fatalf("四舍五入提交错误，got=%v want=33", got)
		}
		if got := RoundSliderCommit(1.5, 10, 80); got != 80 {
			t.Fatalf("越界上限应钳位到 maxV，got=%v want=80", got)
		}
	})

	t.Run("StepSliderValue 键盘步进与上下限钳位", func(t *testing.T) {
		next, frac := StepSliderValue(50, 0, 100, 5, +1)
		if next != 55 || math.Abs(frac-0.55) > 1e-6 {
			t.Fatalf("右步进失败: next=%v frac=%v", next, frac)
		}
		next, frac = StepSliderValue(98, 0, 100, 5, +1)
		if next != 100 || frac != 1 {
			t.Fatalf("上限钳位失败: next=%v frac=%v", next, frac)
		}
		next, frac = StepSliderValue(2, 0, 100, 5, -1)
		if next != 0 || frac != 0 {
			t.Fatalf("下限钳位失败: next=%v frac=%v", next, frac)
		}
	})

	t.Run("ShouldBypassClickGuard 仅在连续拖拽态放行", func(t *testing.T) {
		if ShouldBypassClickGuard(false, false, false) {
			t.Fatal("普通点击不应绕过 clickGuard")
		}
		if !ShouldBypassClickGuard(true, false, false) {
			t.Fatal("色板拖拽应绕过 clickGuard")
		}
		if !ShouldBypassClickGuard(false, true, false) {
			t.Fatal("配额时间轴拖拽应绕过 clickGuard")
		}
		if !ShouldBypassClickGuard(false, false, true) {
			t.Fatal("布局编辑器滑块拖拽应绕过 clickGuard")
		}
	})
}

func TestWindowBoundsAndSidebarFold(t *testing.T) {
	t.Run("1080p@150% DPI (1280x672) 必须收缩窗口高度不越界", func(t *testing.T) {
		laptop := WorkArea{Left: 0, Top: 0, Right: 1280, Bottom: 672, Primary: true}
		rect, minW, minH := ComputeInitialWindowBounds(1220, 760, []WorkArea{laptop})
		if rect.Height > laptop.Height() {
			t.Fatalf("初始高度 %d 超过工作区高度 %d", rect.Height, laptop.Height())
		}
		if rect.Width > laptop.Width() {
			t.Fatalf("初始宽度 %d 超过工作区宽度 %d", rect.Width, laptop.Width())
		}
		if rect.Y < laptop.Top || rect.Y+rect.Height > laptop.Bottom {
			t.Fatalf("初始窗口纵坐标越界: rect=%+v work=%+v", rect, laptop)
		}
		if minW > rect.Width || minH > rect.Height {
			t.Fatalf("最小尺寸 (%d,%d) 不应大于初始尺寸 (%d,%d)", minW, minH, rect.Width, rect.Height)
		}
	})

	t.Run("800x600 极小屏双向钳位", func(t *testing.T) {
		tiny := WorkArea{Left: 0, Top: 0, Right: 800, Bottom: 600, Primary: true}
		in := WindowRect{X: 120, Y: 80, Width: 1220, Height: 760}
		got, changed := ClampWindowBounds(in, []WorkArea{tiny})
		if !changed {
			t.Fatal("极小屏应触发尺寸与位置收缩")
		}
		if got.Width > 800 || got.Height > 600 || got.X < 0 || got.Y < 0 {
			t.Fatalf("收缩后仍越界: %+v", got)
		}
	})

	t.Run("1920x1080 与 4K@200% (1920x1040) 保持理想尺寸并居中", func(t *testing.T) {
		desktop := WorkArea{Left: 0, Top: 0, Right: 1920, Bottom: 1040, Primary: true}
		rect, minW, minH := ComputeInitialWindowBounds(1220, 760, []WorkArea{desktop})
		if rect.Width != 1220 || rect.Height != 760 {
			t.Fatalf("大屏应保留 1220x760，实际 %+v", rect)
		}
		if minW != 800 || minH != 600 {
			t.Fatalf("大屏最小尺寸应为 800x600，实际 %dx%d", minW, minH)
		}
	})

	t.Run("负数副屏与拔掉副屏恢复", func(t *testing.T) {
		primary := WorkArea{Left: 0, Top: 0, Right: 1920, Bottom: 1040, Primary: true}
		leftNeg := WorkArea{Left: -1920, Top: 0, Right: 0, Bottom: 1040, Primary: false}
		in := WindowRect{X: -1500, Y: 100, Width: 1000, Height: 680}
		got, changed := ClampWindowBounds(in, []WorkArea{primary, leftNeg})
		if changed || got != in {
			t.Fatalf("有效负数副屏坐标应保留，got=%+v changed=%v", got, changed)
		}
		// 拔掉左副屏后应回到主屏
		recovered, changed := ClampWindowBounds(in, []WorkArea{primary})
		if !changed || recovered.X < primary.Left || recovered.X+recovered.Width > primary.Right {
			t.Fatalf("拔掉副屏后应回主屏，got=%+v changed=%v", recovered, changed)
		}
	})

	t.Run("窄窗自动折叠侧栏阈值", func(t *testing.T) {
		if !ShouldFoldSidebar(800, false) {
			t.Fatal("800px 宽度应自动折叠侧栏")
		}
		if !ShouldFoldSidebar(899, false) {
			t.Fatal("899px 宽度应自动折叠侧栏")
		}
		if !ShouldFoldSidebar(960, false) {
			t.Fatal("960px (< 980) 宽度应自动折叠侧栏")
		}
		if ShouldFoldSidebar(1020, false) {
			t.Fatal("1020px 且未手动折叠时应保持展开")
		}
		if !ShouldFoldSidebar(1220, true) {
			t.Fatal("用户手动折叠时即使宽屏也应保持折叠")
		}
	})
}

func TestFontPickerLayoutAndFiltering(t *testing.T) {
	viewports := []struct {
		name string
		w, h float32
	}{
		{"800x600", 800, 600},
		{"1280x672_150dpi", 1280, 672},
		{"1920x1080", 1920, 1080},
		{"ultra_short_460", 720, 460},
	}
	for _, vp := range viewports {
		t.Run(vp.name, func(t *testing.T) {
			lay := ComputeFontPickerLayout(vp.w, vp.h)
			if lay.PanelX < 0 || lay.PanelY < 0 {
				t.Fatalf("弹窗左上角越界: %+v", lay)
			}
			if lay.PanelX+lay.PanelW > vp.w+0.5 || lay.PanelY+lay.PanelH > vp.h+0.5 {
				t.Fatalf("弹窗超出视口 (%vx%v): %+v", vp.w, vp.h, lay)
			}
			// 关键回归：搜索框与列表之间必须保持明确间距，杜绝重叠
			if lay.ListY < lay.SearchY+lay.SearchH+8 {
				t.Fatalf("搜索框与列表发生重叠或间距不足: search=[%v..%v] listY=%v",
					lay.SearchY, lay.SearchY+lay.SearchH, lay.ListY)
			}
			if lay.ListH < 80 {
				t.Fatalf("列表可视高度过小: %v", lay.ListH)
			}
		})
	}

	t.Run("FilterFontFamilies 无硬上限且正确去重过滤", func(t *testing.T) {
		var sys []string
		for i := 0; i < 160; i++ {
			sys = append(sys, fmt.Sprintf("SystemFont-%03d", i))
		}
		// 注入重复项验证去重
		sys = append(sys, "SystemFont-010", "Microsoft YaHei UI")
		all := FilterFontFamilies([]string{"Microsoft YaHei UI", "Segoe UI"}, sys, "Microsoft YaHei UI", "")
		if len(all) != 162 {
			t.Fatalf("不应截断超过 100 项的字体列表，want=162 got=%d", len(all))
		}
		if all[0] != "Microsoft YaHei UI" {
			t.Fatalf("默认字体应置顶，got=%q", all[0])
		}
		filtered := FilterFontFamilies([]string{"Microsoft YaHei UI"}, sys, "Microsoft YaHei UI", "font-15")
		if len(filtered) != 10 {
			t.Fatalf("大小写不敏感子串过滤数量错误: got=%d want=10", len(filtered))
		}
	})
}

func TestMicaSurfaceClampBodySponsorAndWrapping(t *testing.T) {
	t.Run("ResolveMicaSurface 依据真实 backdropMica 与主题态决定透明度", func(t *testing.T) {
		darkMica := ResolveMicaSurface(true, true, false)
		if !darkMica.UseMicaBackdrop || darkMica.CanvasAlpha != 0 || darkMica.SidebarAlpha <= 0 || darkMica.SidebarAlpha >= 0.85 {
			t.Fatalf("深色 Mica 开启时应启用半透明层次: %+v", darkMica)
		}
		lightMica := ResolveMicaSurface(true, false, false)
		if !lightMica.UseMicaBackdrop || lightMica.CanvasAlpha != 0 || lightMica.SidebarAlpha <= 0 {
			t.Fatalf("浅色 Mica 开启时应启用半透明层次: %+v", lightMica)
		}
		noMica := ResolveMicaSurface(false, true, false)
		if noMica.UseMicaBackdrop || noMica.CanvasAlpha != 1 || noMica.SidebarAlpha != 1 {
			t.Fatalf("Mica 未激活时应回退不透明表面: %+v", noMica)
		}
		hcMica := ResolveMicaSurface(true, true, true)
		if hcMica.UseMicaBackdrop || hcMica.CanvasAlpha != 1 {
			t.Fatalf("高对比度模式必须禁用半透明: %+v", hcMica)
		}
	})

	t.Run("ClampBodyWidth 窄窗不得越界溢出", func(t *testing.T) {
		if got := ClampBodyWidth(760, 68); got != 692 {
			t.Fatalf("760-68 应得 692，got=%v", got)
		}
		if got := ClampBodyWidth(200, 232); got != 0 {
			t.Fatalf("侧栏大于窗口宽时 bodyW 不应为负，got=%v", got)
		}
		if got := ClampBodyWidth(500, 68); got != 432 {
			t.Fatalf("窄窗不应强行撑大到 560 导致越界，got=%v", got)
		}
	})

	t.Run("ComputeSponsorDialogLayout 短视口启用内部滚动且关闭按钮不重叠", func(t *testing.T) {
		short := ComputeSponsorDialogLayout(800, 460)
		if short.DialogH > 460 {
			t.Fatalf("短视口弹窗高度越界: %+v", short)
		}
		if !short.NeedsScroll {
			t.Fatalf("460px 短视口应开启内部滚动: %+v", short)
		}
		if short.BodyTop+short.BodyH+short.FooterGap > short.CloseBtnTop+0.5 {
			t.Fatalf("内容滚动区与底部关闭按钮重叠: bodyEnd=%v closeTop=%v gap=%v",
				short.BodyTop+short.BodyH, short.CloseBtnTop, short.FooterGap)
		}
		tall := ComputeSponsorDialogLayout(1220, 820)
		if tall.NeedsScroll {
			t.Fatalf("820px 正常视口不应强行需要滚动: %+v", tall)
		}
		if tall.BodyTop+tall.BodyH+tall.FooterGap > tall.CloseBtnTop+0.5 {
			t.Fatalf("正常视口内容区与底部关闭按钮重叠: %+v", tall)
		}
	})

	t.Run("WrappedTextHeight 长路径与中文诊断自动折行", func(t *testing.T) {
		longPath := `C:\Users\Administrator\AppData\Local\DotIsle\Backups\2026-12-28\dotisle-settings-backup-rollback-snapshot-v6.json`
		lines := EstimateWrappedLines(longPath, 320, 12)
		if lines < 2 {
			t.Fatalf("长路径在 320px 宽容器下应折为多行，实际 lines=%d", lines)
		}
		h := WrappedTextHeight(longPath, 320, 12, 18)
		if h < float32(lines)*18 {
			t.Fatalf("折行高度不足: h=%v lines=%d", h, lines)
		}
		zhDiag := strings.Repeat("插件安全校验拦截：检测到非只读脚本字段与非法路径穿越风险；", 3)
		zhLines := EstimateWrappedLines(zhDiag, 360, 11.5)
		if zhLines < 2 {
			t.Fatalf("长中文诊断在 360px 下应折行，实际 lines=%d", zhLines)
		}
	})
}
