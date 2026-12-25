package ui

import (
	"github.com/egoist/mygo/ui"
)

// Theme previews use the same neutral tokens as the full control center.
func (a *App) appearanceBody(c *ui.Context, p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	if a.PrefsReadOnly {
		Label(c, "偏好配置只读保护中（原文件已保留，外部修复后可重载）", x+4, y+6, 12, s.Primary, true, w-140)
		Button(c, p, "重新加载偏好", x+w-124, y, 120, 32, "重新加载", "", true, true, func() {
			if err := a.reloadProtectedPrefs(); err != nil {
				a.pushToast("偏好重载失败：" + err.Error())
			} else {
				a.pushToast("已重新加载偏好并解除只读保护")
			}
		})
		y += 38
		Button(c, p, "备份并覆盖损坏偏好", x+4, y, 180, 32, "备份并覆盖", "", true, true, func() {
			if err := a.confirmOverwriteCorruptPrefs(); err != nil {
				a.pushToast("损坏偏好覆盖失败：" + err.Error())
			} else {
				a.pushToast("已备份损坏偏好并写入当前配置")
			}
		})
		y += 38
	}
	Label(c, "外观模式", x+4, y, 14, s.OnSurface, true, w-8)
	y += 34
	current := a.leafString("SettingsTheme", "System")
	tw := (w - 24) / 3
	for i, item := range [][2]string{{"跟随系统", "System"}, {"浅色", "Light"}, {"深色", "Dark"}} {
		xx := x + float32(i)*(tw+12)
		button := ui.ButtonBase(c).Absolute().Left(xx).Top(y).Width(tw).Height(160).
			Radius(20).Label("外观" + item[0]).Cursor(ui.CursorPointer)
		surfaceStyle(&button, p, s.Container, 20)
		if current == item[1] {
			button.Border(2, Col(s.Primary))
		}
		if button.Clicked() {
			before := a.Prefs
			if item[1] != "System" {
				a.Prefs.Dark = item[1] == "Dark"
			}
			if !a.savePrefs() {
				a.Prefs = before
			} else {
				a.pushNative("SettingsTheme", item[1])
			}
		}
		button.Children(func() {
			preview := ui.Box(c).Absolute().Left(12).Top(12).Width(tw - 24).Height(102).Radius(12).Clip()
			preview.Children(func() {
				parts := 1
				if i == 0 {
					parts = 2
				}
				for part := 0; part < parts; part++ {
					dark := i == 2 || i == 0 && part == 1
					palette := fallbackScheme(dark)
					pw := (tw - 24) / float32(parts)
					ui.Box(c).Absolute().Left(float32(part) * pw).Top(0).Width(pw).Height(102).Background(Col(palette.Surface)).Clip().Children(func() {
						ui.Box(c).Absolute().Left(0).Top(0).Width(pw * .25).Height(102).Background(Col(palette.SecondaryContainer))
						for row := 0; row < 3; row++ {
							ui.Box(c).Absolute().Left(7).Top(20 + float32(row)*15).Width(pw*.25 - 14).Height(4).Radius(2).Background(Col(palette.OnSurfaceVariant))
						}
						ui.Box(c).Absolute().Left(pw*.25 + 9).Top(14).Width(pw * .52).Height(5).Radius(2).Background(Col(palette.OnSurface))
						for row := 0; row < 2; row++ {
							ui.Box(c).Absolute().Left(pw*.25 + 8).Top(31 + float32(row)*31).Width(pw*.75 - 16).Height(25).Radius(6).Background(Col(palette.Container))
						}
					})
				}
			})
			Label(c, item[0], 16, 128, 13, s.OnSurface, current == item[1], tw-50)
			if current == item[1] {
				Icon(c, "check", tw-34, 127, 18, s.Primary)
			}
		})
	}
	y += 180
	y = a.pastelSettings(c, p, x, y, w)
	settingCard(c, x, y, w, 164, s.Container)
	contrast := a.leafBool("DynamicColorHighContrast", false)
	appearanceToggleRow(c, p, "增强颜色对比", x, y, w, 82, "增强颜色对比", "提高文字和边界的辨识度", contrast, func() { a.pushNative("DynamicColorHighContrast", !contrast) })
	animationOn := a.leafBool("Animation", !a.Prefs.ReducedMotion)
	appearanceToggleRow(c, p, "减少动态效果", x, y+82, w, 82, "减少动态效果", "减少弹性与过渡，保留状态反馈", !animationOn, func() {
		before := a.Prefs
		a.Prefs.ReducedMotion = animationOn
		if !a.savePrefs() {
			a.Prefs = before
			return
		}
		a.pushNative("Animation", !animationOn)
	})
	y += 184
	return a.backgroundSettingsBody(c, p, x, y, w)
}

// Appearance rows share one trailing guide and center the two-line text block.
func appearanceToggleRow(c *ui.Context, p *Palette, label string, x, y, w, h float32, title, detail string, on bool, onClick func()) {
	textY := y + (h-LineHeight(14)-4-LineHeight(12))/2
	Label(c, title, x+24, textY, 14, p.Scheme.OnSurface, false, w-124)
	Label(c, detail, x+24, textY+LineHeight(14)+4, 12, p.Scheme.OnSurfaceVariant, false, w-124)
	Switch(c, p, label, x+w-64, y+(h-20)/2-3, on, onClick)
}

func updateChannelLocked(phase string) bool {
	switch phase {
	case "checking", "downloading", "switching", "verifying", "ready", "applying", "restarting":
		return true
	}
	return false
}

// Channel state is acknowledged by the native updater, never guessed locally.
func (a *App) aboutBody(c *ui.Context, p *Palette, x, y, w float32) float32 {
	return a.aboutNeoSwissBody(c, p, x, y, w)
}
