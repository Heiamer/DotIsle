package ui

import (
	"math"

	"github.com/egoist/mygo/ui"
)

// opticalReduced 检查系统级透明/高对比度无障碍降级开关。
func opticalReduced(c *ui.Context, p *Palette) bool {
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

// opticalPrismFlowConic 保持无彩色极简曜光高光弧，绝不引入廉价彩虹色散边。
func opticalPrismFlowConic(dark bool, angle float32) ui.ConicGradient {
	if dark {
		return ui.ConicGradient{
			Angle: angle,
			Oklab: true,
			Stops: []ui.GradientStop{
				{Color: AlphaCol(0xFFFFFF, 0.28), At: 0.00},
				{Color: AlphaCol(0xFFFFFF, 0.11), At: 0.28},
				{Color: AlphaCol(0xFFFFFF, 0.04), At: 0.55},
				{Color: AlphaCol(0xFFFFFF, 0.14), At: 0.80},
				{Color: AlphaCol(0xFFFFFF, 0.28), At: 1.00},
			},
		}
	}
	return ui.ConicGradient{
		Angle: angle,
		Oklab: true,
		Stops: []ui.GradientStop{
			{Color: AlphaCol(0xFFFFFF, 0.98), At: 0.00},
			{Color: AlphaCol(0xE2E8F0, 0.65), At: 0.25},
			{Color: AlphaCol(0x111827, 0.09), At: 0.54},
			{Color: AlphaCol(0xFFFFFF, 0.78), At: 0.78},
			{Color: AlphaCol(0xFFFFFF, 0.98), At: 1.00},
		},
	}
}

func opticalOverlayFill(p *Palette) ui.Color {
	if p != nil && p.Dark {
		return AlphaCol(0x15171D, 0.96)
	}
	return AlphaCol(0xF6F7FA, 0.96)
}

// opticalOverlayStyle 将悬浮面板、抽屉与命令面板配置为 L3 磨砂建筑玻璃层。
func opticalOverlayStyle(c *ui.Context, e *ui.Element, p *Palette, radius float32, specularRim bool, angle float32) {
	if opticalReduced(c, p) {
		e.Background(Col(p.Scheme.Container)).Radius(radius).Border(1, Col(p.Scheme.Outline)).NoShadow()
		elevationStyle(e, p, elevationDialog)
		return
	}
	e.Background(opticalOverlayFill(p)).Radius(radius).NoShadow()
	if specularRim {
		e.Border(1, AlphaCol(0xFFFFFF, 0.85)).BorderConicGradient(opticalPrismFlowConic(p.Dark, angle))
	} else {
		e.Border(1, AlphaCol(0xFFFFFF, 0.80)).BorderConicGradient(opticalFresnelConic(p.Dark))
	}
	if !p.Dark {
		e.InsetShadow(0, 1, 0, 0, AlphaCol(0xFFFFFF, 0.96))
	} else {
		e.InsetShadow(0, 1, 0, 0, AlphaCol(0xFFFFFF, 0.18))
	}
	elevationStyle(e, p, elevationDialog)
}
