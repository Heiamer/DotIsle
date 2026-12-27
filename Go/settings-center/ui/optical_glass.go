package ui

import (
	"math"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// opticalReduced 检查系统级透明/高对比度无障碍降级开关。
func opticalReduced(p *Palette) bool {
	c := ui.Current()
	if c != nil {
		pref := c.Preferences()
		if pref.ReduceTransparency || pref.HighContrast {
			return true
		}
	}
	return p != nil && p.HighContrast
}

// opticalFlowAngle 返回与自然光场呼吸微调同步的镜面棱光角度。
func (a *App) opticalFlowAngle(base float32) float32 {
	if a == nil {
		return base
	}
	return base + float32(math.Sin(a.lightField.phase*0.42)*12.0)
}

// opticalFresnelConic 生成无彩色浮法光学玻璃棱边：顺应左上受光面高光与右下极细玻璃厚度收边。
func opticalFresnelConic(dark bool) ui.ConicGradient {
	if dark {
		return ui.ConicGradient{
			Angle: 315,
			Oklab: true,
			Stops: []ui.GradientStop{
				{Color: AlphaCol(0xFFFFFF, 0.20), At: 0.00},
				{Color: AlphaCol(0xFFFFFF, 0.08), At: 0.25},
				{Color: AlphaCol(0xFFFFFF, 0.025), At: 0.55},
				{Color: AlphaCol(0xFFFFFF, 0.09), At: 0.80},
				{Color: AlphaCol(0xFFFFFF, 0.20), At: 1.00},
			},
		}
	}
	return ui.ConicGradient{
		Angle: 315,
		Oklab: true,
		Stops: []ui.GradientStop{
			{Color: AlphaCol(0xFFFFFF, 0.98), At: 0.00},
			{Color: AlphaCol(0xFFFFFF, 0.68), At: 0.24},
			{Color: AlphaCol(0x1E293B, 0.15), At: 0.54},
			{Color: AlphaCol(0xFFFFFF, 0.74), At: 0.78},
			{Color: AlphaCol(0xFFFFFF, 0.98), At: 1.00},
		},
	}
}

func opticalOverlayFill(p *Palette) s.Color {
	if p != nil && p.Dark {
		return AlphaCol(0x15171D, 0.96)
	}
	return AlphaCol(0xF6F7FA, 0.96)
}

func opticalOverlayStyle(e *ui.Element, p *Palette, _ float32, _ bool, _ float32) {
	overlayStyle(e, p)
}
