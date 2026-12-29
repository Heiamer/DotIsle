package ui

import (
	"dotisle/settings/i18n"
	"dotisle/settings/themes"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// Theme previews use the same neutral tokens as the full control center.
func (a *App) appearanceBody(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	if a.PrefsReadOnly {
		Label(tr(i18n.KeyUiSettingsDefaultAcb1c19f), x+4, y+6, 12, s.Primary, true, w-140)
		Button(p, tr(i18n.KeyUiSettingsDefault81d71cb4), x+w-124, y, 120, 32, tr(i18n.KeyUiSettingsDefault5982c44c), "", true, true, func() {
			if err := a.reloadProtectedPrefs(); err != nil {
				a.pushToast(tr(i18n.KeyUiSettingsDefaultBea86af3) + err.Error())
			} else {
				a.pushToast(tr(i18n.KeyUiSettingsDefault454be9a2))
			}
		})
		y += 38
		Button(p, tr(i18n.KeyUiSettingsDefault6dd3d6e4), x+4, y, 180, 32, tr(i18n.KeyUiSettingsDefaultE6842e4b), "", true, true, func() {
			if err := a.confirmOverwriteCorruptPrefs(); err != nil {
				a.pushToast(tr(i18n.KeyUiSettingsDefaultD019866f) + err.Error())
			} else {
				a.pushToast(tr(i18n.KeyUiSettingsDefaultC3a06582))
			}
		})
		y += 38
	}
	if a.Shell60 {
		t := theme60(p)
		y = SectionHeader60(&t, tr(i18n.KeyUiPagesLeavesB19be9f8), "", x, y, w)
	} else {
		Label(tr(i18n.KeyUiPagesLeavesB19be9f8), x+4, y, 14, s.OnSurface, true, w-8)
		y += 34
	}
	current := a.leafString("SettingsTheme", "System")
	tw := (w - 24) / 3
	for i, item := range [][2]string{{tr(i18n.KeyUiPagesLeavesF4bbd91f), "System"}, {tr(i18n.KeyUiPagesLeaves80ec9e2b), "Light"}, {tr(i18n.KeyUiPagesLeaves30b2c979), "Dark"}} {
		xx := x + float32(i)*(tw+12)
		// TODO(mygo 1.0): .Left(xx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		button := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(xx), style.Top(y), style.Width(tw), style.Height(160), style.Radius(20), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiSettingsDefault09b58aa3) + item[0])
		surfaceStyle(&button, p, s.Container, 20)
		if current == item[1] {
			// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
			button.Style(style.BorderWidth(2), style.BorderColor(Col(s.Primary)))
		}
		// TODO(mygo 1.0): this handler changes a.Prefs.Dark, a.Prefs, which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
		button.OnClick(func() {
			before := a.Prefs
			if item[1] != "System" {
				a.Prefs.Dark = item[1] == "Dark"
			}
			if !a.savePrefs() {
				a.Prefs = before
			} else {
				a.pushNative("SettingsTheme", item[1])
			}
		})
		button.Children(func() {
			// TODO(mygo 1.0): .Width(tw - 24) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			preview := ui.Box().Style(style.Position(style.Absolute), style.Left(12), style.Top(12), style.Width(tw-24), style.Height(102), style.Radius(12), style.Overflow(style.Clip))
			preview.Children(func() {
				parts := 1
				if i == 0 {
					parts = 2
				}
				for part := 0; part < parts; part++ {
					dark := i == 2 || i == 0 && part == 1
					palette := fallbackScheme(dark)
					pw := (tw - 24) / float32(parts)
					// TODO(mygo 1.0): .Left(float32(part) * pw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					// TODO(mygo 1.0): .Width(pw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					// TODO(mygo 1.0): .Background(Col(palette.Surface)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					ui.Box().Style(style.Position(style.Absolute), style.Left(float32(part)*pw), style.Top(0), style.Width(pw), style.Height(102), style.Background(Col(palette.Surface)), style.Overflow(style.Clip)).Children(func() {
						// TODO(mygo 1.0): .Width(pw * .25) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
						// TODO(mygo 1.0): .Background(Col(palette.SecondaryContainer)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
						ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(pw*.25), style.Height(102), style.Background(Col(palette.SecondaryContainer)))
						for row := 0; row < 3; row++ {
							// TODO(mygo 1.0): .Width(pw*.25 - 14) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
							// TODO(mygo 1.0): .Background(Col(palette.OnSurfaceVariant)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
							ui.Box().Style(style.Position(style.Absolute), style.Left(7), style.Top(20+float32(row)*15), style.Width(pw*.25-14), style.Height(4), style.Radius(2), style.Background(Col(palette.OnSurfaceVariant)))
						}
						// TODO(mygo 1.0): .Left(pw*.25 + 9) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
						// TODO(mygo 1.0): .Width(pw * .52) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
						// TODO(mygo 1.0): .Background(Col(palette.OnSurface)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
						ui.Box().Style(style.Position(style.Absolute), style.Left(pw*.25+9), style.Top(14), style.Width(pw*.52), style.Height(5), style.Radius(2), style.Background(Col(palette.OnSurface)))
						for row := 0; row < 2; row++ {
							// TODO(mygo 1.0): .Left(pw*.25 + 8) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
							// TODO(mygo 1.0): .Width(pw*.75 - 16) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
							// TODO(mygo 1.0): .Background(Col(palette.Container)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
							ui.Box().Style(style.Position(style.Absolute), style.Left(pw*.25+8), style.Top(31+float32(row)*31), style.Width(pw*.75-16), style.Height(25), style.Radius(6), style.Background(Col(palette.Container)))
						}
					})
				}
			})
			Label(item[0], 16, 128, 13, s.OnSurface, current == item[1], tw-50)
			if current == item[1] {
				Icon("check", tw-34, 127, 18, s.Primary)
			}
		})
	}
	y += 180
	y = a.pastelSettings(p, x, y, w)
	contrast := a.leafBool("DynamicColorHighContrast", false)
	setContrast := func() { a.pushNative("DynamicColorHighContrast", !contrast) }
	animationOn := !a.reducedMotion()
	setMotion := func() {
		before := a.Prefs
		a.Prefs.ReducedMotion = animationOn
		if !a.savePrefs() {
			a.Prefs = before
			return
		}
		a.pushNative("Animation", !animationOn)
	}
	if a.Shell60 {
		t := theme60(p)
		y = SectionHeader60(&t, tr(i18n.KeyUiSettingsDefault6d38f61b), "", x, y, w)
		card60(&t, x, y, w, 2*themes.RowHeight56, themes.RadiusCard60)
		y = generalToggle60(&t, x, y, w, tr(i18n.KeyUiPagesLeaves4c1fa922), tr(i18n.KeyUiSettingsDefault6a5f3cb4), tr(i18n.KeyUiPagesLeaves4c1fa922), contrast, true, setContrast)
		return generalToggle60(&t, x, y, w, tr(i18n.KeyUiPagesLeavesAd25121b), tr(i18n.KeyUiSettingsDefault89f9793b), tr(i18n.KeyUiPagesLeavesAd25121b), !animationOn, false, setMotion) + themes.CardGap60
	}
	settingCard(x, y, w, 164, s.Container)
	appearanceToggleRow(p, tr(i18n.KeyUiPagesLeaves4c1fa922), x, y, w, 82, tr(i18n.KeyUiPagesLeaves4c1fa922), tr(i18n.KeyUiPagesLeavesB60ad758), contrast, setContrast)
	appearanceToggleRow(p, tr(i18n.KeyUiPagesLeavesAd25121b), x, y+82, w, 82, tr(i18n.KeyUiPagesLeavesAd25121b), tr(i18n.KeyUiSettingsDefault164e3895), !animationOn, setMotion)
	y += 184
	return a.backgroundSettingsBody(p, x, y, w)
}

// Appearance rows share one trailing guide and center the two-line text block.
func appearanceToggleRow(p *Palette, label string, x, y, w, h float32, title, detail string, on bool, onClick func()) {
	textY := y + (h-LineHeight(14)-4-LineHeight(12))/2
	Label(title, x+24, textY, 14, p.Scheme.OnSurface, false, w-124)
	Label(detail, x+24, textY+LineHeight(14)+4, 12, p.Scheme.OnSurfaceVariant, false, w-124)
	Switch(p, label, x+w-64, y+(h-20)/2-3, on, onClick)
}

func updateChannelLocked(phase string) bool {
	switch phase {
	case "checking", "downloading", "switching", "verifying", "ready", "applying", "restarting":
		return true
	}
	return false
}

// Channel state is acknowledged by the native updater, never guessed locally.
func (a *App) aboutBody(p *Palette, x, y, w float32) float32 {
	return a.aboutNeoSwissBody(p, x, y, w)
}
