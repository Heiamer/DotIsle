// The island settings body (island_settings.rs), tabs 128–134. Shared row builders
// mirror the Rust helpers: heading (+44), toggle panels (76 per row + 12), choice
// panels (108), range panels (96), color rows (74).
package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"math"
	"strings"

	"dotisle/settings/themes"
	mygostyle "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// islandSetting reads one island setting with its default. Motion/Spring keys are
// flat wire names but live nested in the state map (settings.json stores a Motion
// object); model.rs setting() does the same prefix demux for the Rust UI.
func (a *App) islandSetting(key string, def any) any {
	s := a.settings()
	if rest, ok := strings.CutPrefix(key, "Motion"); ok {
		if g, ok := s["Motion"].(map[string]any); ok {
			if v, ok := g[rest]; ok && v != nil {
				return v
			}
		}
		return def
	}
	if rest, ok := strings.CutPrefix(key, "Spring"); ok {
		if g, ok := s["Motion"].(map[string]any); ok {
			if sp, ok := g["Spring"].(map[string]any); ok {
				if v, ok := sp[rest]; ok && v != nil {
					return v
				}
			}
		}
		return def
	}
	// A JSON null means "automatic". Returning it would make islandFloat
	// report 0 for CapsuleCornerRadius and the legacy slider would paint the
	// island square; fall back to def exactly like Motion/Spring above.
	if v, ok := s[key]; ok && v != nil {
		return v
	}
	return def
}

func (a *App) islandBool(key string, def bool) bool {
	v, _ := a.islandSetting(key, def).(bool)
	return v
}

func (a *App) islandString(key, def string) string {
	v, _ := a.islandSetting(key, def).(string)
	return v
}

func (a *App) islandFloat(key string, def float64) float64 {
	v, _ := a.islandSetting(key, def).(float64)
	return v
}

func (a *App) islandHeading(p *Palette, title string, x, y, w float32) float32 {
	return leafHeading(p, title, x, y, w)
}

// Keep native setting keys on the switches for accessibility and input routing.
func (a *App) islandToggles(p *Palette, x, y, w float32, rows []islandToggleRow) float32 {
	if a.Shell60 && a.Page == PageIsland60 {
		if len(rows) == 0 {
			return y
		}
		t := theme60(p)
		const pad = themes.CardPad60
		textW := w - 2*pad - 60
		caption := themes.TypeCaption60
		rowHeight := func(detail string) float32 {
			if textWidth60(detail, caption.Size) > textW {
				return themes.RowHeight56 + caption.LineHeight
			}
			return themes.RowHeight56
		}
		var height float32
		for _, row := range rows {
			height += rowHeight(row.detail)
		}
		card60(&t, x, y, w, height, themes.RadiusCard60)
		for i, row := range rows {
			on := a.islandBool(row.key, row.def)
			if i > 0 {
				rule60(&t, x+pad, y, w-2*pad)
			}
			h := rowHeight(row.detail)
			label60(row.title, x+pad, y+7, themes.TypeBodyStrong60.Size, t.text, 500, textW)
			ui.Text(row.detail).Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x+pad), mygostyle.Top(y+29),
				mygostyle.Width(textW), mygostyle.Font(textFamily60(row.detail)), mygostyle.FontSize(caption.Size),
				mygostyle.FixedLineHeight(caption.LineHeight), mygostyle.TextColor(Col(t.secondary))).IgnoreInput(true)
			toggle60(&t, x+w-pad-36, y+(h-24)/2, on, func() { a.pushNative(row.key, !on) }).Label(row.key)
			y += h
		}
		return y + themes.CardGap60
	}
	s := &p.Scheme
	settingCard(x, y, w, float32(len(rows))*settingToggleH, s.Container)
	for i, row := range rows {
		on := a.islandBool(row.key, row.def)
		top := y + float32(i)*settingToggleH
		if i != 0 {
			settingSeparator(p, x+16, top, w-32)
		}
		settingToggleRow(p, row.key, row.title, row.detail, x+16, top, w-32, on, func() {
			a.pushNative(row.key, !on)
		})
	}
	return y + float32(len(rows))*settingToggleH + 16
}

type islandToggleRow struct {
	title, detail, key string
	def                bool
}

func (a *App) islandChoices(p *Palette, x, y, w float32, title, key, def string, options [][2]string) float32 {
	return leafChoices(p, x, y, w, title, options, a.islandString(key, def), func(value string) { a.pushNative(key, value) })
}

// islandMaterialChoices is islandChoices with read-only legacy migration: a
// stored LiquidGlass value displays as Acrylic and can only be changed back to
// LightField or Acrylic. It never rewrites the saved value until the user acts.
func (a *App) islandMaterialChoices(p *Palette, settings map[string]any, x, y, w float32, title, key, def string) float32 {
	return leafChoices(p, x, y, w, title, materialOptions[:], materialSelectedValue60(settings, key, def), func(value string) { a.pushNative(key, value) })
}

// islandRangeCommitValue quantizes slider fraction f in [0,1] into the valid
// range [min, max]. Fractional ranges (span <= 5, e.g. SpringMass 0.3..2.0)
// preserve 0.1 step precision instead of rounding to invalid integers like 0.
func islandRangeCommitValue(min, max, f float64) float64 {
	f = clamp01(f)
	raw := min + f*(max-min)
	if max-min <= 5 {
		v := math.Round(raw*10) / 10
		if v < min {
			v = min
		}
		if v > max {
			v = max
		}
		return math.Round(v*10) / 10
	}
	v := math.Round(raw)
	if v < min {
		v = min
	}
	if v > max {
		v = max
	}
	return v
}

// islandRange shows the value under the knob while it is being dragged.
func (a *App) islandRange(p *Palette, x, y, w float32, title, key string, def, min, max float64, unit string) float32 {
	t := theme60(p)
	value := a.islandFloat(key, def)
	fraction := (value - min) / (max - min)
	if st := sliderDrags[key]; st != nil && math.Abs(st.frac-clamp01(fraction)) > 1e-6 {
		value = min + st.frac*(max-min)
	}
	text := fmt.Sprintf("%.0f %s", value, unit)
	if max-min <= 5 {
		text = trimFloat(value) + " " + unit
	}
	return rangeRow60(&t, x, y, w, title, text, func(x, y, w float32) {
		Slider(p, key, x, y, w, 28, fraction, true, func(f float64) { a.pushNative(key, islandRangeCommitValue(min, max, f)) })
	})
}

func trimFloat(v float64) string {
	whole := int(v)
	frac := int((v - float64(whole)) * 10)
	if frac < 0 {
		frac = -frac
	}
	return itoa(whole) + "." + itoa(frac)
}

// islandColorRow is a color swatch with its hex value, which opens the picker.
func (a *App) islandColorRow(p *Palette, x, y, w float32, title, key, def string) float32 {
	t := theme60(p)
	const pad, h, buttonW = themes.CardPad60, themes.RowHeight56, float32(100)
	card60(&t, x, y, w, h, 0)
	value := a.islandString(key, def)
	hex, ok := parseHexColor(value)
	if !ok {
		hex = p.Scheme.Primary
	}
	label60(title, x+pad, y+(h-19)/2, themes.TypeBodyStrong60.Size, t.text, 500, w-2*pad-buttonW-44)
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x+w-pad-buttonW-34), mygostyle.Top(y+(h-24)/2), mygostyle.Width(24), mygostyle.Height(24), mygostyle.Radius(themes.RadiusControl60), mygostyle.Background(Col(hex)), mygostyle.BorderWidth(1), hairline60(&t)).IgnoreInput(true)
	entry := Button(p, key, x+w-pad-buttonW, y+(h-32)/2, buttonW, 32, value, "", true, true, func() {
		a.openPicker(key, title, hexValue(value), hexValue(def))
	})
	a.anchorPicker(entry, key)
	return y + h + themes.CardGap60
}

// islandSettingsBody renders one island tab (island_settings.rs render).
func (a *App) islandSettingsBody(p *Palette, x, y, w float32, tab uint8) float32 {
	switch tab {
	case 0:
		return a.islandTabSize(p, x, y, w)
	case 1:
		return a.islandTabMaterial(p, x, y, w)
	case 2:
		return a.islandTabGestures(p, x, y, w)
	case 3:
		return a.islandTabMotion(p, x, y, w)
	case 4:
		return a.islandTabPlayers(p, x, y, w)
	case 5:
		return a.islandTabProgress(p, x, y, w)
	default:
		return a.islandTabTransport(p, x, y, w)
	}
}

// islandTabSize is tab 128: 尺寸与排版.
func (a *App) islandTabSize(p *Palette, x, y, w float32) float32 {
	y = a.islandToggles(p, x, y, w, []islandToggleRow{{
		tr(i18n.KeyUiPagesIsland91733b25), tr(i18n.KeyUiPagesIsland31d7795a), "AutoCompactWidth", true}})
	if a.Shell60 {
		t := theme60(p)
		Button60(&t, tr(i18n.KeyUiPagesIslandCa243416), x, y, 182, 36, tr(i18n.KeyUiPagesIslandCa243416), "", ButtonKindSecondary, true, func() { a.showIslandGroup60(0, 0) })
		y += 50
	}
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland06da3f07), x, y, w)
	Label(tr(i18n.KeyUiPagesIsland7875a943), x, y-4, 12, p.Scheme.OnSurfaceVariant, false, w-8)
	y += 26
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland3df60a0d), x, y, w)
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIsland8aee0b0a), "CompactWidth", 260, 140, 480, "px")
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIslandA35ec238), "AutoCompactMaxWidth", 420, 140, 480, "px")
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIsland6638e3e9), "FontSize", 14, 11, 20, "px")
	Button(p, tr(i18n.KeyUiPagesIsland4989ce7c), x, y, 180, 34, tr(i18n.KeyUiPagesIslandBc651052), "", true, true, func() {
		a.pushNative("FontSize", 14.0)
	})
	Button(p, tr(i18n.KeyUiPagesIsland9c8d9980), x+192, y, 140, 34, tr(i18n.KeyUiPagesIslandA681ef76), "", true, true, func() {
		a.command("resetAppearance", nil)
	})
	y += 64
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIslandB50d4d83), x, y, w)
	family := a.islandString("IslandFontFamily", defaultIslandFont)
	familyLabel := tr(i18n.KeyUiFontpicker622e51a5)
	if family != defaultIslandFont {
		familyLabel = family
	}
	settingCard(x, y, w, 150, p.Scheme.Container)
	Label(tr(i18n.KeyUiPagesIsland9d5eae86), x+24, y+14, 15, p.Scheme.OnSurface, true, 200)
	Label(familyLabel, x+w-262, y+14, 12, p.Scheme.OnSurfaceVariant, false, 240)
	// TODO(mygo 1.0): .Background(Col(p.Scheme.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x+24), mygostyle.Top(y+42), mygostyle.Width(w-48), mygostyle.Height(40), mygostyle.Radius(10), mygostyle.Background(Col(p.Scheme.High))).Children(func() {
		CenteredText(tr(i18n.KeyUiPagesIsland2546c043), x, 0, w-48, 40, 18, p.Scheme.OnSurface, false)
	})
	Button(p, tr(i18n.KeyUiPagesIsland6b0b0433), x+24, y+94, 150, 42, tr(i18n.KeyUiPagesIsland6b0b0433), "search", true, true, func() {
		a.openFontPicker()
	})
	if family != defaultIslandFont {
		Button(p, tr(i18n.KeyUiPagesIsland5a781bbd), x+184, y+94, 150, 42, tr(i18n.KeyUiCoui20A191935b), "", true, true, func() {
			a.pushNative("IslandFontFamily", defaultIslandFont)
		})
	}
	y += 166
	y = a.islandToggles(p, x, y, w, []islandToggleRow{{
		tr(i18n.KeyUiPagesIsland26400eee), tr(i18n.KeyUiPagesIslandFa413083), "TimerMonoDigits", true}})
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland9ef2afa9), x, y, w)
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{tr(i18n.KeyUiMusicStage600ebcdd0a), tr(i18n.KeyUiPagesIslandBffa161a), "WordHighlight", true},
		{tr(i18n.KeyUiPagesIsland2f8d161e), tr(i18n.KeyUiPagesIsland36174d80), "CompactTranslation", true},
		{tr(i18n.KeyUiPagesIsland1fade57a), tr(i18n.KeyUiPagesIsland1b415379), "ChineseTwoLine", true},
		{tr(i18n.KeyUiPagesIsland72022eff), tr(i18n.KeyUiPagesIslandE6e7795c), "Translation", true},
		{tr(i18n.KeyUiPagesIslandFbd1126b), tr(i18n.KeyUiPagesIsland00291026), "TranslationButton", true},
	})
	return y
}

// islandTabMaterial is tab 129: 材质与取色.
func (a *App) islandTabMaterial(p *Palette, x, y, w float32) float32 {
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland7cc0a586), x, y, w)
	y = a.islandChoices(p, x, y, w, tr(i18n.KeyUiPagesIsland50a7e7c2), "IslandColorSource", "Content",
		[][2]string{{tr(i18n.KeyUiPagesIsland060bd69b), "Content"}, {tr(i18n.KeyUiPagesIsland6a5656af), "System"}, {tr(i18n.KeyUiPagesIsland8c74f963), "Custom"}})
	entry := Button(p, tr(i18n.KeyUiPagesIsland8dc6d159), x, y, 160, 34, tr(i18n.KeyUiPagesIsland7134194a), "", true, true, func() {
		current := hexValue(a.islandString("IslandDynamicSeedColor", "#A9E6CD"))
		a.openPicker("IslandDynamicSeedColor", tr(i18n.KeyUiPagesIsland5f7df3b3), current, 0xA9E6CD)
	})
	a.anchorPicker(entry, "IslandDynamicSeedColor")
	y += 64
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{tr(i18n.KeyUiPagesIsland14355dc6), tr(i18n.KeyUiPagesIsland8d6f448b), "CoverBackground", false},
		{tr(i18n.KeyUiPagesIsland5c35405d), tr(i18n.KeyUiPagesIslandF458afb8), "ExpandedMonetEnabled", true},
		{tr(i18n.KeyUiPagesIslandC817d645), tr(i18n.KeyUiPagesIsland6c911e47), "WordHighlight", true},
		{tr(i18n.KeyUiPagesIsland906b6402), tr(i18n.KeyUiPagesIsland3fcce46b), "LyricColorFromCover", false},
		{tr(i18n.KeyUiPagesIsland7a95cba6), tr(i18n.KeyUiPagesIslandEc38fc6f), "ExpandedCoverOverlay", false},
	})
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland8c2c013d), x, y, w)
	y = a.islandColorRow(p, x, y, w, tr(i18n.KeyUiPagesIsland936fc2ab), "ExpandedTextColor", "#FFFFFF")
	y = a.islandColorRow(p, x, y, w, tr(i18n.KeyUiPagesIslandB1330e98), "ExpandedComponentColor", "#A9E6CD")
	y = a.islandColorRow(p, x, y, w, tr(i18n.KeyUiPagesIsland3d039942), "LyricProgressColor", "#FFFFFF")
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland1d858407), x, y, w)
	materialSettings := migrateIslandMaterialSettings60(a.settings())
	for _, row := range []struct{ title, key, def string }{
		{tr(i18n.KeyUiPagesIsland0e1c2f0a), "ClassicCapsuleMaterial", islandMaterialDefaults60["ClassicCapsuleMaterial"]},
		{tr(i18n.KeyUiPagesIsland7329d883), "IslandMaterial", islandMaterialDefaults60["IslandMaterial"]},
		{tr(i18n.KeyUiPagesIsland7e3e2987), "PopupMaterial", islandMaterialDefaults60["PopupMaterial"]},
	} {
		y = a.islandMaterialChoices(p, materialSettings, x, y, w, row.title, row.key, row.def)
	}
	y = a.islandToggles(p, x, y, w, []islandToggleRow{})
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIslandA29233cf), x, y, w)
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIsland2554667f), "IslandOpacity", 100, 25, 100, "%")
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland7098aa07), x, y, w)
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIslandBf6d5a0c), "AcrylicCardFrost", 40, 0, 100, "%")
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIsland7996a368), "AcrylicCardOpacity", 60, 0, 100, "%")
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIsland4479f2f1), "AcrylicCapsuleFrost", 40, 0, 100, "%")
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIslandFdfea9ab), "AcrylicCapsuleOpacity", 0, 0, 100, "%")
	return y
}

// islandTabGestures is tab 130: 交互与系统提示.
func (a *App) islandTabGestures(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	if a.Shell60 && a.Page == PageIsland60 {
		t := theme60(p)
		card60(&t, x, y, w, themes.RowHeight56, themes.RadiusCard60)
		y = SettingRow60(&t, x+themes.CardPad60, y, w-2*themes.CardPad60, tr(i18n.KeyUiPagesIsland846cabb5), tr(i18n.KeyUiPagesIsland4ed4c1e8), false, func(rx, ry, rh float32) {
			Button60(&t, tr(i18n.KeyUiPagesIsland7b5a5bcc), rx-108, ry+(rh-30)/2, 108, 30, tr(i18n.KeyUiPagesIsland7b5a5bcc), "play_arrow", ButtonKindSecondary, true, a.startGestureTutorial)
		}) + themes.CardGap60
	} else {
		settingCard(x, y, w, 104, s.PrimaryContainer)
		Label(tr(i18n.KeyUiPagesIsland846cabb5), x+24, y+19, 18, s.OnPrimaryContainer, true, w-230)
		Label(tr(i18n.KeyUiPagesIsland811289f1), x+24, y+54, 12, s.OnPrimaryContainer, false, w-230)
		Button(p, tr(i18n.KeyUiPagesIsland7b5a5bcc), x+w-174, y+29, 150, 46, tr(i18n.KeyUiPagesIsland7b5a5bcc), "play_arrow", false, true, a.startGestureTutorial)
		y += 128
	}
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIslandDa51fa4d), x, y, w)
	on := a.islandBool("IslandKeepVisibleEnabled", false)
	if a.Shell60 && a.Page == PageIsland60 {
		y = a.islandToggles(p, x, y, w, []islandToggleRow{{tr(i18n.KeyUiPagesIsland50ef3fa1), tr(i18n.KeyUiPagesIslandA3fdcd88), "IslandKeepVisibleEnabled", false}})
	} else {
		settingCard(x, y, w, 88, s.Container)
		ToggleRow(p, "IslandKeepVisibleEnabled", x+24, y+12, w-48, tr(i18n.KeyUiPagesIsland50ef3fa1), tr(i18n.KeyUiPagesIslandA3fdcd88), on, func() {
			a.pushNative("IslandKeepVisibleEnabled", !on)
		})
		y += 104
	}
	if on {
		y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland14b8497e), x, y, w)
		y = a.islandToggles(p, x, y, w, []islandToggleRow{
			{tr(i18n.KeyUiPagesIsland89b4aa63), tr(i18n.KeyUiPagesIslandBb98f1a6), "IslandResidentShowTime", true},
			{tr(i18n.KeyUiPagesIsland97ebe06e), tr(i18n.KeyUiPagesIsland1c28ecd2), "IslandResidentShowSystem", false},
			{tr(i18n.KeyUiPagesIsland25552a25), tr(i18n.KeyUiPagesIsland22becfb5), "IslandResidentShowDevices", false},
		})
	}
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{tr(i18n.KeyUiPagesIsland917dcf5c), tr(i18n.KeyUiPagesIsland93ad9907), "HideWhenPaused", true},
		{tr(i18n.KeyUiPagesIsland2dc65e40), tr(i18n.KeyUiPagesIsland1e2abf58), "AlwaysOnTop", true},
	})
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIslandDfb8374b), x, y, w)
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{tr(i18n.KeyUiDockModeCard8a68e1d6), tr(i18n.KeyUiPagesIslandF5dbd121), "HoverExpand", false},
		{tr(i18n.KeyUiPagesIslandE75abc5d), tr(i18n.KeyUiPagesIsland612af88c), "ClickAnywhereExpand", true},
		{tr(i18n.KeyUiPagesIsland1fa09416), tr(i18n.KeyUiPagesIsland25b47d32), "SwipeActivities", true},
	})
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIslandFa2f33db), x, y, w)
	y = a.islandChoices(p, x, y, w, tr(i18n.KeyUiPagesIslandA375a3ae), "HiddenDisplay", "Strip",
		[][2]string{{tr(i18n.KeyUiPagesIslandFa69939c), "None"}, {tr(i18n.KeyUiPagesIsland8442d0ce), "Strip"}, {"Mini", "Mini"}})
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{tr(i18n.KeyUiPagesIsland0d4b972f), tr(i18n.KeyUiPagesIsland2f949a76), "EdgeHoverRevealEnabled", false},
		{tr(i18n.KeyUiPagesIslandB2175da3), tr(i18n.KeyUiPagesIslandA3d3a984), "Floating", false},
		{tr(i18n.KeyUiPagesIsland475729b5), tr(i18n.KeyUiPagesIsland768641fb), "MusicClickOpenApp", false},
	})
	if !a.Shell60 {
		y = a.islandToggles(p, x, y, w, []islandToggleRow{{tr(i18n.KeyUiPagesIsland722889ca), tr(i18n.KeyUiPagesIslandB5909b2b), "HideIslandWhenFullscreen", true}})
		y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland5723b30d), x, y, w)
		settingCard(x, y, w, 64, p.Scheme.Container)
		Label(tr(i18n.KeyUiPagesIsland43b3381b), x+24, y+22, 15, p.Scheme.OnSurface, true, 100)
		a.islandDisplayPicker(x+w-234, y+14, 210, 36)
		y += 80
	}
	y = a.persistentModeCard(p, x, y, w)
	y = a.dockAndIdleCards(p, x, y, w)
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland2f2987a3), x, y, w)
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{tr(i18n.KeyUiPagesIsland2f2987a3), tr(i18n.KeyUiPagesIsland5ce29951), "SystemStateHintsEnabled", true},
	})
	y = a.islandChoices(p, x, y, w, tr(i18n.KeyUiPagesIsland3c380400), "SystemStateHintPlacement", "Island",
		[][2]string{{tr(i18n.KeyUiPagesIsland60ceab3e), "Island"}, {tr(i18n.KeyUiPagesIsland865e85a4), "Bottom"}})
	Button(p, tr(i18n.KeyUiPagesIslandCd9fe1c6), x, y, 152, 44, tr(i18n.KeyUiPagesIslandDe062c71), "dialpad", true, true, func() {
		a.command("toggleVisibility", nil)
	})
	Button(p, tr(i18n.KeyUiPagesIsland7ca5d540), x+168, y, 152, 44, tr(i18n.KeyUiPagesIsland7ca5d540), "", true, true, func() {
		a.command("notificationPreview", nil)
	})
	return y + 64
}

// islandTabMotion is tab 131: 光效、动效与圆角.
func (a *App) islandTabMotion(p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland03ba90b4), x, y, w)
	lineH := chipGridH60(w-32, len(lineModes60))
	card60(&t, x, y, w, lineH+110, 0)
	a.linePicker60(&t, x+16, y+16, w-32)
	layerY := y + 16 + lineH + 14
	label60(tr(i18n.KeyUiPagesIsland18f73e34), x+16, layerY+7, 13, t.secondary, 400, 64)
	a.lyricLayers60(&t, x+86, layerY, w-102)
	detail := tr(i18n.KeyUiPagesIslandA73c96c9)
	if !a.Connected {
		detail = tr(i18n.KeyUiPagesIsland5618c0ec)
	}
	label60(detail, x+16, layerY+40, 12, t.muted, 400, w-32)
	y += lineH + 128
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIslandA3ab04e4), x, y, w)
	wordH := chipGridH60(w-32, len(wordModes60))
	card60(&t, x, y, w, wordH+62, 0)
	a.wordPicker60(&t, x+16, y+14, w-32)
	label60(tr(i18n.KeyUiPagesIsland5ef71867), x+18, y+wordH+28, 12, t.secondary, 400, w-36)
	y += wordH + 82
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland7ee800bb), x, y, w)
	card60(&t, x, y, w, 252, 0)
	for i, row := range []struct{ title, hint, key string }{
		{tr(i18n.KeyUiMusicStage608ce92f2a), tr(i18n.KeyUiPagesIsland9fa3fd91), "MusicGlowEnabled"},
		{tr(i18n.KeyUiPagesIslandFd5de4d3), tr(i18n.KeyUiPagesIsland80ca3463), "TimerGlowEnabled"},
		{tr(i18n.KeyUiPagesIsland7892d515), tr(i18n.KeyUiPagesIslandBcecc28a), "UpdateGlowEnabled"},
	} {
		row := row
		yy := y + float32(i)*64
		on := a.leafBool(row.key, false)
		label60(row.title, x+18, yy+10, 14, t.text, 500, w-96)
		label60(row.hint, x+18, yy+34, 12, t.secondary, 400, w-96)
		toggle60(&t, x+w-60, yy+20, on, func() { a.pushNative(row.key, !on) }).Key(row.key).Label(row.title).AccessSelected(on)
		rule60(&t, x+18, yy+63, w-36)
	}
	label60(tr(i18n.KeyUiPagesIsland51d8d6fb), x+18, y+212, 14, t.text, 500, w-224)
	segmented60(&t, []string{tr(i18n.KeyUiPagesIsland2a7115eb), tr(i18n.KeyUiPagesIslandCdb76f7b)}, x+w-200, y+205, 182, 34, boolInt(a.islandString("MusicGlowMode", "Breath") == "Rhythm"), func(i int) {
		a.pushNative("MusicGlowMode", []string{"Breath", "Rhythm"}[i])
	})
	y += 272
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland7add5b59), x, y, w)
	y = a.motionCurveEditor(p, x, y, w)
	// def/min/max mirror island_settings.rs motion rows; the ranges must stay
	// inside config.rs validate_setting or the island silently rejects the commit
	// and the knob snaps back (MotionDuration 250–1200, Collapse 150–700, Gap 0–24,
	// Spring* 100–1000/10–80/0.3–2, CapsuleCornerRadius 8–48; 0 used to square
	// the collapsed capsule and is now rejected natively, so the knob must not
	// offer it).
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIsland55a5ccf4), "MotionDuration", 480, 250, 1200, "ms")
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIslandBc101d5b), "MotionCollapseDuration", 440, 150, 700, "ms")
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIsland54e24b56), "MotionGap", 8, 0, 24, "px")
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIslandFeb7546b), "SpringMass", 0.8, 0.3, 2, "")
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIsland8f9a1717), "SpringStiffness", 380, 100, 1000, "")
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIsland0f244720), "SpringDamping", 28, 10, 80, "")
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIsland7f5a8cd9), "CapsuleCornerRadius", 21, 8, 32, "px")
	return y
}

var playerGroups = [][2]any{
	{tr(i18n.KeyUiPagesIsland47ee5944), [][2]string{{tr(i18n.KeyUiPagesIslandDb667837), "Netease"}, {tr(i18n.KeyUiPagesIsland5e10a94c), "QQMusic"}, {tr(i18n.KeyUiPagesIslandFef57041), "Kugou"}, {tr(i18n.KeyUiPagesIsland338461be), "Kuwo"}, {tr(i18n.KeyUiPagesIslandFe0f117a), "SodaMusic"}}},
	{tr(i18n.KeyUiPagesIsland3a6c14c4), [][2]string{{"Spotify", "Spotify"}, {"Apple Music", "AppleMusic"}, {"YouTube Music", "YouTubeMusic"}}},
	{tr(i18n.KeyUiPagesIsland2d657654), [][2]string{{"PotPlayer", "PotPlayer"}, {"Foobar2000", "Foobar2000"}, {"MusicBee", "MusicBee"}, {"AIMP", "AIMP"}, {"Salt Player", "SaltPlayer"}}},
	{tr(i18n.KeyUiPagesIslandA6e1a3a0), [][2]string{{tr(i18n.KeyUiPagesIsland9604c88f), "LXMusic"}, {"MusicFree", "MusicFree"}, {"Cider", "Cider"}, {"YesPlayMusic", "YesPlayMusic"}}},
}

// islandTabPlayers is tab 132: 播放器与同步.
func (a *App) islandTabPlayers(p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland6d38bb89), x, y, w)
	card60(&t, x, y, w, 132, 0)
	mode := a.islandString("PlayerResponseMode", "All")
	label60(tr(i18n.KeyUiPagesIsland3b007a30), x+18, y+14, 14, t.text, 500, w-36)
	label60(tr(i18n.KeyUiPagesIslandA14461ec), x+18, y+35, 12, t.secondary, 400, w-36)
	segmented60(&t, []string{tr(i18n.KeyUiPagesIslandAf9fff86), tr(i18n.KeyUiPagesIslandB1ccdcfd)}, x+w-234, y+16, 216, 34, boolInt(mode == "Selected"), func(i int) {
		a.pushNative("PlayerResponseMode", []string{"All", "Selected"}[i])
	})
	rule60(&t, x+18, y+66, w-36)
	label60(tr(i18n.KeyUiPagesIslandD7d48c7a), x+18, y+80, 14, t.text, 500, w-36)
	label60(tr(i18n.KeyUiPagesIsland4b6ef4f2), x+18, y+101, 12, t.secondary, 400, w-36)
	y += 132 + themes.CardGap60
	if mode == "Selected" {
		selected := strings.ToLower(a.islandString("SelectedSources", ""))
		for _, group := range playerGroups {
			title, _ := group[0].(string)
			players, _ := group[1].([][2]string)
			y = a.islandHeading(p, title, x, y, w)
			cw := (w - 16) / 3
			for i, player := range players {
				pid := player[1]
				on := strings.Contains(selected, strings.ToLower(pid))
				Chip(p, "player-"+pid, x+float32(i%3)*(cw+8), y+float32(i/3)*42, cw, 34,
					player[0], on, func() {
						a.togglePlayer(pid)
					})
			}
			y += float32((len(players)+2)/3)*42 + 12
		}
	}
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{tr(i18n.KeyUiPagesIsland08e12ff1), tr(i18n.KeyUiPagesIslandCa3aff95), "BrowserMediaEnabled", false},
	})
	y = a.islandHeading(p, tr(i18n.KeyUiPagesIsland4319e8cb), x, y, w)
	y = a.islandRange(p, x, y, w, tr(i18n.KeyUiPagesIsland44c31cd2), "OffsetMilliseconds", 0, -5000, 5000, "ms")
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{tr(i18n.KeyUiPagesIslandBdbb3813), tr(i18n.KeyUiPagesIslandAf984dd9), "OnlineSongInfo", true},
	})
	return y
}

// togglePlayer flips one player in the SelectedSources list (model.rs player_selection).
func (a *App) togglePlayer(id string) {
	current := a.islandString("SelectedSources", "")
	var list []string
	for _, item := range strings.Split(current, ";") {
		if item = trimSpace(item); item != "" {
			list = append(list, item)
		}
	}
	found := false
	for i, item := range list {
		if equalFold(item, id) {
			list = append(list[:i], list[i+1:]...)
			found = true
			break
		}
	}
	if !found {
		list = append(list, id)
	}
	a.pushNative("SelectedSources", list)
}

func trimSpace(s string) string {
	start, end := 0, len(s)
	for start < end && (s[start] == ' ' || s[start] == '\t') {
		start++
	}
	for end > start && (s[end-1] == ' ' || s[end-1] == '\t') {
		end--
	}
	return s[start:end]
}

// Keys must match dotisle_render::progress::ThumbStyle; the old Dot/Ring/
// Rounded/Petal names were rejected by the native setting, so clicks did nothing.
var leafProgressThumbs = [][2]string{
	{tr(i18n.KeyUiPagesIsland3f566944), "Pill"}, {tr(i18n.KeyUiPagesIslandE0062378), "Circle"}, {tr(i18n.KeyUiPagesIslandF296d9be), "Square"}, {tr(i18n.KeyUiPagesIslandCe8122fe), "Diamond"},
	{tr(i18n.KeyUiPagesIslandD32afa00), "Heart"}, {tr(i18n.KeyUiPagesIslandD24c64a8), "Flower"}, {tr(i18n.KeyUiPagesIslandB307ce67), "Clam"}, {tr(i18n.KeyUiPagesIsland8bc54e65), "Puffy"},
}

var musicBarStyles = [][2]string{
	{tr(i18n.KeyUiPagesIsland8beedd9b), "Normal"}, {tr(i18n.KeyUiPagesIsland6b8475c7), "Wavy"}, {tr(i18n.KeyUiPagesIsland9978b8a7), "Rounded"}, {tr(i18n.KeyUiPagesIsland989eff94), "Thin"},
	{tr(i18n.KeyUiPagesIslandE5c1e116), "Thick"}, {tr(i18n.KeyUiPagesIsland204be2bc), "Gradient"}, {tr(i18n.KeyUiPagesIsland21ce5add), "Segmented"}, {tr(i18n.KeyUiLayoutEditor8fba6cd6), "Dots"},
}

func (a *App) islandTabProgress(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	y = a.islandToggles(p, x, y, w, []islandToggleRow{{tr(i18n.KeyUiPagesIsland81801c29), tr(i18n.KeyUiPagesIslandAd830f51), "ProgressBarGlow", true}})
	y = a.islandHeading(p, tr(i18n.KeyUiLayoutEditor75a1e503), x, y, w)
	y = a.styleChipGrid(p, x, y, w, musicBarStyles, "ProgressBarStyle", "Normal")
	thumbOn := a.islandBool("ProgressBarThumbEnabled", false)
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{tr(i18n.KeyUiPagesIsland5743eb12), tr(i18n.KeyUiPagesIsland16feef76), "ProgressBarThumbEnabled", false},
		{tr(i18n.KeyUiLayoutEditorD3446a59), tr(i18n.KeyUiPagesIslandB1863f75), "ProgressBarThumbSpin", false},
	})
	if thumbOn {
		y = a.islandHeading(p, tr(i18n.KeyUiLayoutEditorC3f6b864), x, y, w)
		y = a.styleChipGrid(p, x, y, w, leafProgressThumbs, "ProgressBarThumb", "Pill")
	}
	// Live preview of the current bar and thumb style at full width.
	settingCard(x, y, w, 72, s.Container)
	a.drawProgressPreview(p, x+16, y+22, w-32, thumbOn)
	return y + 88
}

// styleChipGrid lays out style chips four per row.
func (a *App) styleChipGrid(p *Palette, x, y, w float32, styles [][2]string, key, def string) float32 {
	selected := a.islandString(key, def)
	cw := (w - 48 - 3*8) / 4
	for i, style := range styles {
		value := style[1]
		Chip(p, key+value, x+24+float32(i%4)*(cw+8), y+float32(i/4)*50, cw, 38, style[0],
			selected == value, func() {
				a.pushNative(key, value)
			})
	}
	return y + float32((len(styles)+3)/4)*50 + 16
}

func canonicalTransportTheme(value string) string {
	switch value {
	case "Ripple":
		return "Reef"
	case "Glaze":
		return "Mist"
	default:
		return value
	}
}

func (a *App) islandTabTransport(p *Palette, x, y, w float32) float32 {
	y = a.islandHeading(p, tr(i18n.KeyUiLayoutEditor8cc18397), x, y, w)
	return transportCards(p, x+24, y, w-48, a.islandString("TransportTheme", "Layered"), func(value string) {
		a.pushNative("TransportTheme", value)
	})
}

func transportCards(p *Palette, x, y, w float32, selected string, choose func(string)) float32 {
	s := &p.Scheme
	themes := [][2]string{
		{tr(i18n.KeyUiPagesIslandA9122695), "Reef"}, {tr(i18n.KeyUiPagesIslandC45b8095), "Sand"}, {tr(i18n.KeyUiPagesIsland21e663c4), "Mist"},
		{tr(i18n.KeyUiPagesIsland01a508ad), "InkIsle"}, {tr(i18n.KeyUiPagesIsland47395159), "Tide"}, {tr(i18n.KeyUiPagesIsland3c873385), "Whitespace"},
		{tr(i18n.KeyUiPagesIsland68452e6c), "Halo"}, {tr(i18n.KeyUiPagesIslandD878bb54), "Layered"},
	}
	selected = canonicalTransportTheme(selected)
	columns := min(3, max(1, int((w+12)/144)))
	cw := (w+12)/float32(columns) - 12
	for i, theme := range themes {
		value := theme[1]
		cardX := x + float32(i%columns)*(cw+12)
		cardY := y + float32(i/columns)*104
		on := selected == value
		// TODO(mygo 1.0): .Left(cardX) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(cardY) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(cw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		card := ui.ButtonBase().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(cardX), mygostyle.Top(cardY), mygostyle.Width(cw), mygostyle.Height(92), mygostyle.Radius(16)).Label(tr(i18n.KeyUiOverviewEditor70b20820) + theme[0] + tr(i18n.KeyUiExtensions20E848ddd4))
		if on {
			// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
			// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
			card.Style(mygostyle.Background(Col(s.PrimaryContainer))).Style(mygostyle.BorderWidth(2), mygostyle.BorderColor(Col(s.Primary)))
		} else {
			// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
			// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
			card.Style(mygostyle.Background(Col(s.Container))).Style(mygostyle.BorderWidth(1), mygostyle.BorderColor(Col(s.OutlineVariant)))
		}
		card.OnClick(func() {
			choose(value)
		})
		card.Children(func() {
			// 6.0 高定暗夜玻璃播控预览（与 C++ TransportPainter 1:1 对齐，彻底告别老旧绿/白方块）
			playBg, playInk := Col(0xF4F6FA), Col(0x101218)
			playRadius, playBorder, playBorderW := float32(20), mygostyle.Transparent, float32(0)
			sideBg := mygostyle.Transparent
			sideRadius := float32(15)
			switch value {
			case "Layered":
				playBg, playInk, playRadius = AlphaCol(s.OnSurface, .14), Col(s.OnSurface), 20
			case "Reef": // 白玉柔圆
				playBg, playInk, playRadius = Col(0x161A22), Col(0xFFFFFF), 20
			case "Sand": // 极细微光环
				playBg, playInk, playRadius = AlphaCol(s.OnSurface, .05), Col(s.OnSurface), 20
				playBorder, playBorderW = AlphaCol(s.OnSurface, .34), 1.0
			case "Mist": // 冰雾超椭圆玻璃键
				playBg, playInk, playRadius = AlphaCol(s.OnSurface, .12), Col(s.OnSurface), 13
				playBorder, playBorderW = AlphaCol(s.OnSurface, .26), 1.0
				sideBg, sideRadius = AlphaCol(s.OnSurface, .07), 10
			case "InkIsle": // 曜黑精雕内嵌键
				playBg, playInk, playRadius = Col(0x151820), Col(0xFFFFFF), 20
				playBorder, playBorderW = AlphaCol(0xFFFFFF, .22), 1.0
				sideBg, sideRadius = AlphaCol(s.OnSurface, .10), 15
			case "Tide": // 冰白双态微圆组
				playBg, playInk, playRadius = AlphaCol(s.Primary, .20), Col(s.Primary), 20
				playBorder, playBorderW = AlphaCol(s.Primary, .30), 0.9
				sideBg, sideRadius = AlphaCol(s.OnSurface, .09), 15
			case "Whitespace": // 纯享线绘
				playBg, playInk, playRadius = mygostyle.Transparent, Col(s.OnSurface), 20
			case "Halo": // 纤细双层星环
				playBg, playInk, playRadius = AlphaCol(s.OnSurface, .07), Col(s.OnSurface), 20
				playBorder, playBorderW = AlphaCol(s.OnSurface, .65), 1.4
			}
			// Row, not the default column: a column stacks the three keys and pushes
			// the play key onto the card's bottom edge.
			// TODO(mygo 1.0): .Left(cw/2 - 62) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			key := ui.Box().Style(mygostyle.Direction(mygostyle.Horizontal), mygostyle.Position(mygostyle.Absolute), mygostyle.Left(cw/2-62), mygostyle.Top(14), mygostyle.Width(124), mygostyle.Height(40))
			key.Style(mygostyle.Justify(mygostyle.Center), mygostyle.Align(mygostyle.Center), mygostyle.Gap(8)).Children(func() {
				prev := ui.Box().Style(mygostyle.Width(30), mygostyle.Height(30), mygostyle.Radius(sideRadius), mygostyle.Background(sideBg), mygostyle.Justify(mygostyle.Center), mygostyle.Align(mygostyle.Center))
				prev.Children(func() {
					// TODO(mygo 1.0): .TextColor(Col(s.OnSurface)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					ui.Icon(TransportSymbol(value, "prev")).Style(mygostyle.FontSize(18), mygostyle.TextColor(Col(s.OnSurface)))
				})
				// TODO(mygo 1.0): .Background(playBg) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				play := ui.Box().Style(mygostyle.Width(40), mygostyle.Height(40), mygostyle.Justify(mygostyle.Center), mygostyle.Align(mygostyle.Center), mygostyle.Radius(playRadius), mygostyle.Background(playBg), mygostyle.BorderWidth(playBorderW), mygostyle.BorderColor(playBorder))
				play.Children(func() {
					// TODO(mygo 1.0): .TextColor(playInk) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					ui.Icon(TransportSymbol(value, "play")).Style(mygostyle.FontSize(20), mygostyle.TextColor(playInk))
				})
				playNext := ui.Box().Style(mygostyle.Width(30), mygostyle.Height(30), mygostyle.Radius(sideRadius), mygostyle.Background(sideBg), mygostyle.Justify(mygostyle.Center), mygostyle.Align(mygostyle.Center))
				playNext.Children(func() {
					// TODO(mygo 1.0): .TextColor(Col(s.OnSurface)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					ui.Icon(TransportSymbol(value, "next")).Style(mygostyle.FontSize(18), mygostyle.TextColor(Col(s.OnSurface)))
				})
			})
			CenteredText(theme[0], 0, 58, cw, 24, 12, s.OnSurface, on)
		})
	}
	return y + float32((len(themes)+columns-1)/columns)*104 + 16
}
