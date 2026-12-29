// The settings leaf pages (tabs 0..9), ported 1:1 from the Vello renderers:
// views.rs fn settings (group rows), preferences_ui.rs (toggles/choices/range/
// action/sound_section/extra), appearance.rs, background.rs, software_update.rs
// and module_management.rs. Original theme only; layout constants, sizes, colors
// and Chinese strings are copied verbatim from the Rust sources.
package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"math"
	"os"
	"strings"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// leafSettingsBody dispatches one leaf tab (views.rs fn settings + extra) and
// returns the content height for the scroll bounds.
func (a *App) leafSettingsBody(p *Palette, x, y, w float32, tab uint8) float32 {
	switch tab {
	case 0:
		return a.appearanceBody(p, x, y, w)
	case 1:
		return a.lyricBody(p, x, y, w)
	case 2:
		return a.notificationPrefsBody(p, x, y, w)
	case 3:
		return a.aboutBody(p, x, y, w)
	case 4:
		return a.windowBody(p, x, y, w)
	case 5:
		return a.devicesBody(p, x, y, w)
	case 6:
		return a.soundsBody(p, x, y, w)
	case 7:
		return a.appRulesBody(p, x, y, w)
	case 8:
		return a.focusPrefsBody(p, x, y, w)
	case 9:
		return a.moduleManagerBody(p, x, y, w)
	}
	return y
}

// ---- shared row builders (preferences_ui.rs helpers) --------------------------------

type leafToggleRow struct {
	title, detail, key string
	def                bool
}

func leafHeading(p *Palette, title string, x, y, w float32) float32 {
	t := theme60(p)
	return couiCategory60(&t, title, x, y+4, w)
}

// leafToggles is the toggle panel: rows*76+12, each row 76 DIP with its switch.
func (a *App) leafToggles(p *Palette, x, y, w float32, rows []leafToggleRow) float32 {
	s := &p.Scheme
	settingCard(x, y, w, float32(len(rows))*settingToggleH, s.Container)
	for i, row := range rows {
		on := a.leafBool(row.key, row.def)
		top := y + float32(i)*settingToggleH
		if i != 0 {
			settingSeparator(p, x+16, top, w-32)
		}
		settingToggleRow(p, row.key, row.title, row.detail, x+16, top, w-32, on, func() {
			if row.key == wechatHintsKey {
				if !on {
					a.openWechatWarning()
					return
				}
				a.pushNative(row.key, false)
				a.command("imConfigure", map[string]any{"wechat": false})
				return
			}
			a.pushNative(row.key, !on)
		})
	}
	return y + float32(len(rows))*settingToggleH + 16
}

// leafAction is one settings row in its own card, with a trailing button.
func leafAction(p *Palette, x, y, w float32, title, detail, label string, onClick func()) float32 {
	t := theme60(p)
	const pad, buttonW, h = themes.CardPad60, float32(120), float32(62)
	card60(&t, x, y, w, h, 0)
	textW := w - 2*pad - buttonW - 12
	if detail == "" {
		label60(title, x+pad, y+(h-19)/2, themes.TypeBodyStrong60.Size, t.text, 500, textW)
	} else {
		label60(title, x+pad, y+11, themes.TypeBodyStrong60.Size, t.text, 500, textW)
		label60(detail, x+pad, y+33, 12, t.secondary, 400, textW).Tooltip(detail)
	}
	Button60(&t, title, x+w-pad-buttonW, y+(h-32)/2, buttonW, 32, label, "", ButtonKindSecondary, true, onClick).Label(title)
	return y + h + themes.CardGap60
}

// leafChoices is a card holding one segmented choice.
func leafChoices(p *Palette, x, y, w float32, title string, options [][2]string, current string, onPick func(value string)) float32 {
	t := theme60(p)
	card60(&t, x, y, w, generalChoiceH60(w, len(options)), 0)
	return generalChoice60(&t, x, y, w, title, options, current, false, onPick) + themes.CardGap60
}

// rangeRow60 is a card with title, slider and live value on one line. slider
// draws the control into the box it is given.
func rangeRow60(t *tokens60, x, y, w float32, title, value string, slider func(x, y, w float32)) float32 {
	const pad, h, valueW = themes.CardPad60, themes.RowHeight56, float32(64)
	card60(t, x, y, w, h, 0)
	trackW := min(float32(320), w-2*pad-valueW-150)
	label60(title, x+pad, y+(h-19)/2, themes.TypeBodyStrong60.Size, t.text, 500, w-2*pad-valueW-trackW-12).Tooltip(title)
	slider(x+w-pad-valueW-trackW, y+(h-28)/2, trackW)
	rightLabel60(value, x+w-pad-valueW, y+(h-18)/2, valueW, 13, t.secondary, false)
	return y + h + themes.CardGap60
}

func (a *App) leafRange(p *Palette, x, y, w float32, title, key string, def, min, max float64, unit string, onCommit func(float64)) float32 {
	t := theme60(p)
	committed := a.leafFloat(key, def)
	value := min + (max-min)*leafSliderFrac(key, committed, min, max)
	return rangeRow60(&t, x, y, w, title, fmt.Sprintf("%.0f %s", value, unit), func(x, y, w float32) {
		leafSettingsSlider(p, title, key, x, y, w, min, max, committed, onCommit)
	})
}

// leafTrailingLabel right-aligns one line inside a max-width box (trailing_label).
func leafTrailingLabel(text string, right, y, size float32, rgb uint32, bold bool, maxw float32) {
	e := ui.Box().Style(style.Position(style.Absolute), style.Left(right-maxw), style.Top(y), style.Width(maxw), style.Height(LineHeight(size)), style.Justify(style.End), style.Align(style.Start))
	e.Children(func() {
		t := ui.Text(text).Style(style.Font(textFamily(text)), style.FontSize(size), style.FixedLineHeight(LineHeight(size)), style.TextColor(Col(rgb)), style.SingleLine(true))
		if bold {
			// TODO(mygo 1.0): .FontWeight is an attribute now: put s.FontWeight(…) in the element's Style, given a signal or a function of the state
			t.Style(style.FontWeight(500))
		}
	})
}

// ---- settings slider (settings_slider.rs) --------------------------------------------

// The kit Slider tracks a 0..1 knob at its own geometry; the Rust settings pages
// draw the MIUIX pill slider (28px track, radius 14, thumb 28*0.36) with a
// commit-on-release contract: preview while dragging, one native edit on release.
type leafSliderState struct {
	frac      float64
	prev      float64
	hadPrev   bool
	commit    float64
	sawCommit bool
	held      bool // the pointer was down in some build since the last release
}

var leafSliders = map[string]*leafSliderState{}

func leafSliderStateFor(key string, committed, min, max float64) *leafSliderState {
	st, ok := leafSliders[key]
	if !ok {
		st = &leafSliderState{frac: leafFraction(committed, min, max), commit: committed}
		leafSliders[key] = st
	}
	return st
}

// leafSliderFrac is the live display fraction of one slider key.
func leafSliderFrac(key string, def, min, max float64) float64 {
	if st, ok := leafSliders[key]; ok {
		return st.frac
	}
	return leafFraction(def, min, max)
}

func leafFraction(v, min, max float64) float64 {
	if max <= min {
		return 0
	}
	f := (v - min) / (max - min)
	if f < 0 {
		return 0
	}
	if f > 1 {
		return 1
	}
	return f
}

// leafSettingsSlider mirrors settings_slider::render: outline_variant pill track,
// primary fill up to the thumb centre plus its radius, white thumb with the same
// shadow, engagement growth while pressed.
func leafSettingsSlider(p *Palette, label, key string, x, y, w float32, min, max, committed float64, onCommit func(float64)) {
	st := leafSliderStateFor(key, committed, min, max)
	fracSig := ui.NewSignal(st.frac)
	ui.Effect(func() { st.frac = fracSig.Get() })
	knob := ui.SliderBase(fracSig, 0, 1).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(28)).
		Label(label).FocusRing(false)
	frac := st.frac
	prev, hadPrev := st.prev, st.hadPrev
	pressed := st.held
	knob.Children(func() { sliderVisual(p, w, 28, frac, true, pressed) })
	// Release commit mirrors kit.Slider: the held flag ends the gesture exactly
	// once even when the last move was already built before the up arrived (a
	// paused real release, or every PostMessage-driven drag); frac != prev alone
	// missed those. Keyboard commits stay behind the Focused() gate so stray
	// slot writes can never persist a value the user never touched.
	commitFrac := func(f float64, rewind bool) {
		v := math.Round(min + (max-min)*f)
		if v < min {
			v = min
		}
		if v > max {
			v = max
		}
		if v != st.commit {
			onCommit(v)
			st.commit = v
			st.sawCommit = true
		}
		// Only a finished gesture snaps the knob to the committed value. Rewinding
		// on keyboard commits too would fight mygo's 0.01 fraction grid: on small
		// ranges one arrow step is worth less than half a unit, so the rounded
		// rewind made every press re-commit the same value forever.
		if rewind {
			st.frac = leafFraction(v, min, max)
			fracSig.Set(st.frac)
		}
	}
	knob.OnPointer(func(ev ui.PointerEvent) {
		switch ev.Kind {
		case ui.PointerPress:
			if ev.Button == 0 {
				st.held = true
				st.commit = committed
				st.sawCommit = true
			}
		case ui.PointerRelease, ui.PointerCancel:
			if st.held {
				st.held = false
				if onCommit != nil {
					commitFrac(st.frac, true)
				}
			}
		}
	})
	if pressed {
		st.held = true
		st.commit = committed
		st.sawCommit = true
	} else if st.held {
		st.held = false
		if onCommit != nil {
			commitFrac(st.frac, true)
		}
	} else if hadPrev && frac != prev && knob.Focused() && onCommit != nil {
		commitFrac(frac, false)
	} else if !pressed {
		// Idle: follow the committed value when it changed elsewhere (snapshot sync).
		if !st.sawCommit || st.commit != committed {
			st.commit = committed
			st.sawCommit = true
			if hadPrev && frac == prev {
				st.frac = leafFraction(committed, min, max)
			}
		}
	}
	st.prev = st.frac
	st.hadPrev = true
}

// ---- inline edit rows (Action::EditSetting dialogs become inline fields) -------------

type leafEditField struct {
	text       string
	lastNative string
	seeded     bool
	focused    bool
}

var (
	leafEditFields = map[string]*leafEditField{}
	leafEditOpen   = map[string]bool{}
)

func leafIsListKey(key string) bool {
	switch key {
	case "IgnoredSources", "NotificationAllowedApps", "NotificationBlockedApps":
		return true
	}
	return false
}

// leafEditNativeText renders the native setting as editable text: arrays join with
// "; " exactly like Action::EditSetting.
func (a *App) leafEditNativeText(key string) string {
	raw, ok := a.settings()[key]
	if !ok {
		return ""
	}
	if leafIsListKey(key) {
		if arr, ok := raw.([]any); ok {
			parts := make([]string, 0, len(arr))
			for _, item := range arr {
				if s, ok := item.(string); ok {
					parts = append(parts, s)
				}
			}
			return strings.Join(parts, "; ")
		}
		return ""
	}
	s, _ := raw.(string)
	return s
}

// leafCommitEdit submits the dialog: list keys split on ';' / '；', trim and drop
// empties (SaveModal DialogKind::Setting); everything else sends the raw string.
func (a *App) leafCommitEdit(key, text string) {
	st := leafEditFields[key]
	if leafIsListKey(key) {
		parts := strings.FieldsFunc(text, func(r rune) bool { return r == ';' || r == '；' })
		list := make([]string, 0, len(parts))
		for _, part := range parts {
			part = strings.TrimSpace(part)
			if part != "" {
				list = append(list, part)
			}
		}
		a.pushNative(key, list)
		if st != nil {
			st.lastNative = strings.Join(list, "; ")
		}
		return
	}
	a.pushNative(key, text)
	if st != nil {
		st.lastNative = text
	}
}

// leafEditRow is the Action::EditSetting row; the button unfolds an inline field
// (the Rust dialog equivalent) and Enter or 保存 commits the native edit.
func (a *App) leafEditRow(p *Palette, x, y, w float32, key, title, detail, button, hint string) float32 {
	s := &p.Scheme
	y = leafAction(p, x, y, w, title, detail, button, func() {
		leafEditOpen[key] = !leafEditOpen[key]
	})
	if !leafEditOpen[key] {
		return y
	}
	st, ok := leafEditFields[key]
	if !ok {
		st = &leafEditField{}
		leafEditFields[key] = st
	}
	native := a.leafEditNativeText(key)
	if !st.seeded || (!st.focused && native != st.lastNative) {
		st.text = native
		st.lastNative = native
		st.seeded = true
	}
	settingCard(x, y, w, 96, s.Container)
	textSig := ui.NewSignal(st.text)
	ui.Effect(func() { st.text = textSig.Get() })
	ti := ui.TextInput(textSig).Placeholder(hint).OnSubmit(func() {
		a.leafCommitEdit(key, st.text)
		leafEditOpen[key] = false
		a.requestRebuild()
	})
	input := ti.Style(style.Position(style.Absolute), style.Left(x+24), style.Top(y+16), style.Width(w-184), style.Height(48), style.FontSize(14), style.TextColor(Col(s.OnSurface)))
	fieldStyle(&input, p)
	st.focused = input.Focused()
	Button(p, tr(i18n.KeyUiCalendarSyncFadf24db)+key, x+w-152, y+18, 128, 44, tr(i18n.KeyUiCalendarSyncFadf24db), "check", true, true, func() {
		a.leafCommitEdit(key, st.text)
		leafEditOpen[key] = false
	})
	return y + 112
}

// ---- snapshot readers ----------------------------------------------------------------

func (a *App) leafBool(key string, def bool) bool {
	if v, ok := a.settings()[key].(bool); ok {
		return v
	}
	return def
}

func (a *App) leafString(key, def string) string {
	if v, ok := a.settings()[key].(string); ok {
		return v
	}
	return def
}

func (a *App) leafFloat(key string, def float64) float64 {
	if v, ok := a.settings()[key].(float64); ok {
		return v
	}
	return def
}

func leafStr(v any, def string) string {
	if s, ok := v.(string); ok {
		return s
	}
	return def
}

// ---- tab 0 · 控制中心外观 (theme_options + background.rs + appearance.rs) -------------

// backgroundSettingsBody is background.rs settings: the panel is 132 when empty and
// 488 once a picture is loaded. Original renders slot 0 (themes.rs background_slot).
func (a *App) backgroundSettingsBody(p *Palette, x, y, w float32) float32 {
	// Shell60 paints an opaque canvas and never calls paintBackground; hide this
	// dead wallpaper panel while keeping prefs.Backgrounds deserializable.
	if a.Shell60 {
		return y
	}
	s := &p.Scheme
	const slot = 0
	if slot >= len(a.Prefs.Backgrounds) {
		return y
	}
	bg := &a.Prefs.Backgrounds[slot]
	loaded := bg.Path != ""
	height := float32(488)
	if !loaded {
		height = 132
	}
	settingCard(x, y, w, height, s.Container)
	Label(tr(i18n.KeyUiPagesLeaves24a40ff2), x+24, y+16, 14, s.OnSurface, true, w-380)
	Label(tr(i18n.KeyUiPagesLeaves57d7f652), x+24, y+46, 12, s.OnSurfaceVariant, false, w-380)
	// Action::BackgroundPick: native file dialog, then the Rust import flow
	// (copy into Data/Backgrounds, set path+enabled, persist preferences.json).
	pickLabel := tr(i18n.KeyUiPagesLeaves18104edf)
	if loaded {
		pickLabel = tr(i18n.KeyUiPagesLeaves294eaf59)
	}
	Button(p, tr(i18n.KeyUiPagesLeaves4bad0847), x+w-300, y+20, 140, 44, pickLabel, "folder", false, true, func() {
		a.pickBackgroundImage()
	})
	Button(p, tr(i18n.KeyUiPagesLeavesB7ef9674), x+w-148, y+20, 124, 44, tr(i18n.KeyUiCoui20A191935b), "", true, loaded, func() {
		a.Prefs.Backgrounds[slot] = prefs.Background{Opacity: 0.3, Brightness: 1, Mode: "Cover"}
		a.savePrefs()
	})
	// background.rs shows Cache::error in the status slot, in the error color, and
	// keeps the hint otherwise.
	status, statusColor := tr(i18n.KeyUiPagesLeaves5e697d9b), s.OnSurfaceVariant
	if _, errMsg := a.wallpaper(); errMsg != "" {
		status, statusColor = errMsg, s.Error
	} else if loaded {
		status = tr(i18n.KeyUiPagesLeavesD0516dec)
	}
	Label(status, x+24, y+90, 12, statusColor, false, w-48)
	if !loaded {
		return y + 148
	}
	ToggleRow(p, tr(i18n.KeyUiPagesLeavesC82ccfb8), x+24, y+120, w-48, tr(i18n.KeyUiPagesLeavesC82ccfb8), tr(i18n.KeyUiPagesLeaves79f41713), bg.Enabled, func() {
		bg.Enabled = !bg.Enabled
		a.savePrefs()
	})
	// BackgroundMode: Cover / Contain chips.
	cw := (w - 56) / 2
	Chip(p, tr(i18n.KeyUiPagesLeavesAb3c1519), x+24, y+200, cw, 40, tr(i18n.KeyUiPagesLeaves8f270bbc), bg.Mode != "Contain", func() {
		bg.Mode = "Cover"
		a.savePrefs()
	})
	Chip(p, tr(i18n.KeyUiPagesLeaves67226037), x+24+cw+8, y+200, cw, 40, tr(i18n.KeyUiPagesLeaves657c48f2), bg.Mode == "Contain", func() {
		bg.Mode = "Contain"
		a.savePrefs()
	})
	// Three preview sliders; commits write the local slot (background_value).
	type leafBgRow struct {
		title, key string
		v, max     float64
		unit       string
	}
	rows := [3]leafBgRow{
		{tr(i18n.KeyUiPagesLeavesF96b62f7), "BackgroundOpacity", bg.Opacity * 100, 100, "%"},
		{tr(i18n.KeyUiPagesLeaves8117b72e), "BackgroundBrightness", bg.Brightness * 100, 200, "%"},
		{tr(i18n.KeyUiPagesLeaves2aba2c46), "BackgroundBlur", bg.Blur, 40, ""},
	}
	for i, row := range rows {
		yy := y + 256 + float32(i)*72
		v := row.max * leafSliderFrac(row.key, row.v, 0, row.max)
		Label(row.title, x+24, yy, 14, s.OnSurface, false, w-200)
		leafTrailingLabel(fmt.Sprintf("%.0f%s", v, row.unit), x+w-24, yy, 12, s.OnSurfaceVariant, false, 88)
		leafSettingsSlider(p, row.title, row.key, x+24, yy+30, w-48, 0, row.max, row.v, func(out float64) {
			b := &a.Prefs.Backgrounds[slot]
			switch row.key {
			case "BackgroundOpacity":
				b.Opacity = clamp01(out / 100)
			case "BackgroundBrightness":
				b.Brightness = out / 100
				if b.Brightness > 2 {
					b.Brightness = 2
				}
			case "BackgroundBlur":
				b.Blur = out
				if b.Blur > 40 {
					b.Blur = 40
				}
			}
			a.savePrefs()
		})
	}
	return y + 504
}

// appearanceColorsBody is appearance.rs render (Original branch).
func (a *App) appearanceColorsBody(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	y = leafChoices(p, x, y, w, tr(i18n.KeyUiPagesLeavesB19be9f8), [][2]string{{tr(i18n.KeyUiPagesLeavesF4bbd91f), "System"}, {tr(i18n.KeyUiPagesLeaves80ec9e2b), "Light"}, {tr(i18n.KeyUiPagesLeaves30b2c979), "Dark"}},
		a.leafString("SettingsTheme", "System"), func(value string) {
			before := a.Prefs
			if value != "System" {
				a.Prefs.Dark = value == "Dark"
			}
			if !a.savePrefs() {
				a.Prefs = before
				return
			}
			a.pushNative("SettingsTheme", value)
		})
	settingCard(x, y, w, 164, s.Container)
	contrast := a.leafBool("DynamicColorHighContrast", false)
	ToggleRow(p, tr(i18n.KeyUiPagesLeaves4c1fa922), x+24, y+8, w-48, tr(i18n.KeyUiPagesLeaves4c1fa922), tr(i18n.KeyUiPagesLeavesB60ad758), contrast, func() {
		a.pushNative("DynamicColorHighContrast", !contrast)
	})
	animationOn := !a.reducedMotion()
	ToggleRow(p, tr(i18n.KeyUiPagesLeavesAd25121b), x+24, y+88, w-48, tr(i18n.KeyUiPagesLeavesAd25121b), tr(i18n.KeyUiPagesLeaves5b1150d2), !animationOn, func() {
		before := a.Prefs
		a.Prefs.ReducedMotion = animationOn
		if !a.savePrefs() {
			a.Prefs = before
			return
		}
		a.pushNative("Animation", !animationOn)
	})
	y += 180
	Label(tr(i18n.KeyUiPagesLeaves26c6b7bb), x+4, y, 12, s.OnSurfaceVariant, false, w-8)
	return y + 30
}

// artworkSeed reports whether a valid cover colour is available (m.artwork seed).
func (a *App) artworkSeed() float64 {
	if v, ok := stateFloat(a.State, "artworkSeed"); ok {
		return v
	}
	// The Go snapshot carries the cover preview path instead of the decoded seed.
	if preview, ok := a.State["musicPreview"].(map[string]any); ok {
		if path, _ := preview["coverPath"].(string); path != "" {
			return 1
		}
	}
	return 0
}

// ---- tab 1 · 歌词与本地文件 (views.rs group + extra tab 1) -----------------------------

func (a *App) lyricBody(p *Palette, x, y, w float32) float32 {
	y = a.leafToggles(p, x, y, w, []leafToggleRow{{tr(i18n.KeyUiPagesLeaves97e67b38), tr(i18n.KeyUiPagesLeaves5ce748f8), "MusicLyricGlow", true}})
	s := &p.Scheme
	y = leafHeading(p, tr(i18n.KeyUiPagesLeaves2ca4e142), x, y, w)
	rows := [][2]string{
		{tr(i18n.KeyUiPagesLeaves3885975c), "Translation"},
		{tr(i18n.KeyUiMusicStage600ebcdd0a), "WordHighlight"},
		{tr(i18n.KeyUiPagesLeaves3798444a), "OnlineSongInfo"},
	}
	details := [3]string{
		tr(i18n.KeyUiPagesLeavesD2e5e5f6),
		tr(i18n.KeyUiPagesLeaves46adc829),
		tr(i18n.KeyUiPagesLeaves505fe60e),
	}
	stored := [3]*bool{&a.Prefs.Translation, &a.Prefs.WordHighlight, &a.Prefs.Online}
	settingCard(x, y, w, float32(len(rows))*settingToggleH, s.Container)
	for i, row := range rows {
		key := row[1]
		on := a.leafBool(key, *stored[i])
		top := y + float32(i)*settingToggleH
		if i > 0 {
			settingSeparator(p, x+16, top, w-32)
		}
		settingToggleRow(p, key, row[0], details[i], x+16, top, w-32, on, func() {
			before := a.Prefs
			*stored[i] = !on
			if !a.savePrefs() {
				a.Prefs = before
				return
			}
			a.pushNative(key, !on)
		})
	}
	y += float32(len(rows))*settingToggleH + themes.CardGap60
	// 本地歌词 folder panel.
	folders := a.localLyricFolders()
	settingCard(x, y, w, 62, s.Container)
	Label(tr(i18n.KeyUiPagesLeaves0372ffc9), x+themes.CardPad60, y+11, 14, s.OnSurface, false, w-180)
	Label(fmt.Sprintf(tr(i18n.KeyUiPagesLeavesC2b2c13e), len(folders)), x+themes.CardPad60, y+33, 12, s.OnSurfaceVariant, false, w-180)
	Button(p, tr(i18n.KeyUiPagesLeaves381ca2b0), x+w-themes.CardPad60-120, y+15, 120, 32, tr(i18n.KeyUiPagesLeavesBb946899), "", true, a.Connected && !a.localFoldersPending, func() {
		a.pickLocalFolder()
	})
	y += 62 + themes.CardGap60
	// Folder list with working per-folder removal (NativeEdit LocalFolders array).
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if len(folders) > 0 {
		h := float32(len(folders))*56 + 16
		settingCard(x, y, w, h, s.Container)
		for i, folder := range folders {
			rowY := y + 8 + float32(i)*56
			// TODO(mygo 1.0): .Top(rowY) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(s.Container)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			inner := ui.Box().Style(style.Position(style.Absolute), style.Left(x+8), style.Top(rowY), style.Width(w-16), style.Height(52), style.Radius(16), style.Background(Col(s.Container)))
			inner.Children(func() {
				Label(folder, 16, 15, 13, s.OnSurface, false, w-150)
			})
			index := i
			IconButton(p, tr(i18n.KeyUiPagesLeavesE036c99a), x+w-64, rowY+6, 44, 44, "close", false, a.Connected && !a.localFoldersPending, func() {
				remaining := make([]string, 0, len(folders)-1)
				remaining = append(remaining, folders[:index]...)
				remaining = append(remaining, folders[index+1:]...)
				a.setLocalLyricFolders(remaining)
			})
		}
		y += h + 16
	}
	// preferences_ui.rs extra(tab 1): Action::IslandSettings(4) → tab 132.
	y = leafAction(p, x, y, w, tr(i18n.KeyUiPagesLeavesB9ec9063), tr(i18n.KeyUiPagesLeavesCa586dfe), tr(i18n.KeyUiPages09b2a4a3), func() {
		a.openSettings(132)
	})
	return y
}

// ---- tab 2 · 应用通知与历史 (preferences_ui.rs extra tab 2) -----------------------------

func (a *App) notificationPrefsBody(p *Palette, x, y, w float32) float32 {
	y = leafHeading(p, tr(i18n.KeyUiPagesLeaves605a85c9), x, y, w)
	y = a.leafToggles(p, x, y, w, []leafToggleRow{
		{tr(i18n.KeyUiPagesLeavesEc6939ad), tr(i18n.KeyUiPagesLeaves5ca2e6cf), "VerificationCodeEnabled", true},
		{tr(i18n.KeyUiPagesLeavesE7435416), tr(i18n.KeyUiPagesLeaves85891764), "NotificationsEnabled", true},
		{tr(i18n.KeyUiPagesHomeCards43fb98fb), tr(i18n.KeyUiPagesLeaves2e9afd91), "PauseNotifications", false},
		{tr(i18n.KeyUiPagesLeaves25f2b27e), tr(i18n.KeyUiPagesLeaves70222dd9), "NotificationClickOpenApp", true},
		{tr(i18n.KeyUiPagesLeavesA73c2ecd), tr(i18n.KeyUiPagesLeaves7d92c70e), "NotificationWhitelistEnabled", false},
		{tr(i18n.KeyUiPagesLeaves59c4ed2b), tr(i18n.KeyUiPagesLeavesD833af3b), "NotificationBlacklistEnabled", false},
	})
	y = a.leafEditRow(p, x, y, w, "NotificationAllowedApps",
		tr(i18n.KeyUiPagesLeaves78fafacf), tr(i18n.KeyUiPagesLeavesA00fcaa2), tr(i18n.KeyUiPagesLeaves353f5ba0), tr(i18n.KeyUiPagesLeavesE0745bd5))
	y = a.leafEditRow(p, x, y, w, "NotificationBlockedApps",
		tr(i18n.KeyUiPagesLeaves269080e3), tr(i18n.KeyUiPagesLeavesA00fcaa2), tr(i18n.KeyUiPagesLeaves353f5ba0), tr(i18n.KeyUiPagesLeaves7f033543))
	y = leafAction(p, x, y, w, tr(i18n.KeyUiPagesLeaves3ab8a785), tr(i18n.KeyUiPagesLeavesBef592f4), tr(i18n.KeyUiPagesIsland7ca5d540), func() {
		a.command("notificationPreview", nil)
	})
	y = leafHeading(p, tr(i18n.KeyUiPagesLeaves195b3d87), x, y, w)
	t60 := theme60(p)
	y += a.imAggregatorCard60(&t60, x, y, w) + 16
	y = a.leafToggles(p, x, y, w, []leafToggleRow{
		{tr(i18n.KeyUiImAggregator6068406df3), tr(i18n.KeyUiPagesLeaves550084f8), wechatHintsKey, false},
		{tr(i18n.KeyUiImAggregator60A05c05ae), tr(i18n.KeyUiPagesLeavesBd5a5b8e), "FeishuMessageHintsEnabled", true},
		{tr(i18n.KeyUiImAggregator6032f35a70), tr(i18n.KeyUiPagesLeavesBb7521bd), "DingTalkMessageHintsEnabled", true},
		{tr(i18n.KeyUiImAggregator60C1983c6d), tr(i18n.KeyUiPagesLeavesE90f0a2e), "WeComMessageHintsEnabled", true},
	})
	if status := stateString(a.State, "", "notificationState", "desktopToast", "message"); status != "" {
		Label(status, x+8, y, 12, p.Scheme.OnSurfaceVariant, false, w-16)
		y += 25
	}
	y = leafHeading(p, tr(i18n.KeyUiDashboardExpanded95ee10e5), x, y, w)
	y = a.leafToggles(p, x, y, w, []leafToggleRow{
		{tr(i18n.KeyUiPagesLeaves419d53e0), tr(i18n.KeyUiPagesLeavesB07fe194), "NotificationHistoryEnabled", true},
	})
	y = a.leafRange(p, x, y, w, tr(i18n.KeyUiPagesLeavesB97c1586), "NotificationHistoryDays", 7, 1, 30, tr(i18n.KeyWidgetUnitDay), func(v float64) {
		a.pushNative("NotificationHistoryDays", int(v))
	})
	y = leafAction(p, x, y, w, tr(i18n.KeyUiPagesLeavesD3d59c09), tr(i18n.KeyUiPagesLeaves2a2620c2), tr(i18n.KeyUiPagesLeaves0e21b089), func() {
		a.navigate(PageNotifications)
	})
	return y
}

// ---- tab 3 · 关于与更新 (software_update.rs render) ------------------------------------

func leafUpdateAction(phase string) (string, string) {
	switch phase {
	case "available":
		return tr(i18n.KeyUiPagesLeavesDfc1ac74), "updateReview"
	case "ready":
		return tr(i18n.KeyUiPagesLeaves33292ab3), "updateApply"
	case "downloading", "switching", "verifying":
		return tr(i18n.KeyUiPagesLeaves7115f2e2), "updateCancel"
	case "skipped":
		return tr(i18n.KeyUiPagesLeaves5665abd4), "updateUnskip"
	case "checking", "applying", "restarting":
		return "", ""
	}
	return tr(i18n.KeyUiPagesLeavesA6df3858), "checkUpdate"
}

func leafUpdateStatus(phase string) string {
	switch phase {
	case "checking":
		return tr(i18n.KeyUiPagesLeavesC8bea479)
	case "available":
		return tr(i18n.KeyUiPagesLeaves01047404)
	case "downloading":
		return tr(i18n.KeyUiPagesLeavesE921821c)
	case "switching":
		return tr(i18n.KeyUiPagesLeaves2865f0c4)
	case "verifying":
		return tr(i18n.KeyUiPagesLeavesFa36cd04)
	case "ready":
		return tr(i18n.KeyUiPagesLeaves8a26edb0)
	case "applying":
		return tr(i18n.KeyUiPagesLeaves51592654)
	case "restarting":
		return tr(i18n.KeyUiPagesLeavesFb05d4ee)
	case "completed":
		return tr(i18n.KeyUiPagesLeavesD8533b3e)
	case "failed":
		return tr(i18n.KeyUiPagesLeavesBb823c06)
	case "cancelled":
		return tr(i18n.KeyUiPagesLeaves8a2d2a67)
	case "skipped":
		return tr(i18n.KeyUiPagesLeaves8e937ad7)
	}
	return tr(i18n.KeyUiPagesLeaves571e8083)
}

// ---- tab 4 · 启动、窗口与字体 (preferences_ui.rs extra tab 4) ---------------------------

func (a *App) windowBody(p *Palette, x, y, w float32) float32 {
	setTheme := func(value string) {
		before := a.Prefs
		if value == "Light" || value == "Dark" {
			a.Prefs.Dark = value == "Dark"
			if !a.savePrefs() {
				a.Prefs = before
				return
			}
		}
		a.pushNative("SettingsTheme", value)
	}
	if a.Shell60 {
		return a.generalWindow60(p, x, y, w, setTheme)
	}
	s := &p.Scheme
	y = leafHeading(p, tr(i18n.KeyUiPagesLeaves8ae6c466), x, y, w)
	y = a.leafToggles(p, x, y, w, []leafToggleRow{
		{tr(i18n.KeyHostTrayAutostart), tr(i18n.KeyUiPagesLeaves0df3d521), "AutoStart", false},
		{tr(i18n.KeyUiPagesLeaves3cdc0534), tr(i18n.KeyUiPagesLeavesCc4b8999), "StartupSignatureEnabled", true},
		{tr(i18n.KeyUiPagesLeavesA211053c), tr(i18n.KeyUiPagesLeaves61838e8b), "StartupGreetingEnabled", true},
	})
	y = leafHeading(p, tr(i18n.KeyUiPagesLeaves1a036082), x, y, w)
	y = leafAction(p, x, y, w, tr(i18n.KeyUiPagesLeaves8b438244), tr(i18n.KeyUiPagesLeaves1d2fc6e5), tr(i18n.KeyWidgetEditSetCity), func() {
		a.cityPromptAsked = true
		a.cityPrompt = &cityPromptState{text: a.configuredWeatherCity()}
		a.Refresh()
	})
	y = a.leafToggles(p, x, y, w, []leafToggleRow{
		{tr(i18n.KeyUiPagesLeaves6191034f), tr(i18n.KeyUiPagesLeavesA3c41c83), "WeatherAlertsEnabled", true},
	})
	y = leafAction(p, x, y, w, tr(i18n.KeyUiHome60E4441369), tr(i18n.KeyUiPagesLeaves8a801535), tr(i18n.KeyUiPagesLeavesDf4154c2), func() { a.navigate(PageHome) })
	y = leafChoices(p, x, y, w, tr(i18n.KeyUiPagesLeavesA61a3fd4), [][2]string{
		{tr(i18n.KeyUiCoui205060421d), "overview"}, {tr(i18n.KeyUiCoui2049dca265), "island"}, {tr(i18n.KeyIslandBadgeTimer), "timers"},
		{tr(i18n.KeyCommonTodoTitle), "todos"}, {tr(i18n.KeyCommonActionSettings), "settings"},
	}, a.leafString("ControlCenterStartPage", "overview"), func(value string) {
		a.pushNative("ControlCenterStartPage", value)
	})
	y = leafChoices(p, x, y, w, tr(i18n.KeyUiPagesLeaves31472ea4), [][2]string{
		{tr(i18n.KeyUiPagesLeavesF4bbd91f), "System"}, {tr(i18n.KeyUiPagesLeaves80ec9e2b), "Light"}, {tr(i18n.KeyUiPagesLeaves30b2c979), "Dark"},
	}, a.leafString("SettingsTheme", "System"), setTheme)
	y = leafHeading(p, tr(i18n.KeyUiPagesHomeCards31855adc), x, y, w)
	// TODO: Action::QuickReminder opens the 一句话快速提醒 dialog (field, preview and
	// quickReminderCommit); the dialog flow lands before this button can work.
	Button(p, tr(i18n.KeyUiPagesHomeCards31855adc), x, y, 180, 44, tr(i18n.KeyUiPagesLeaves03876984), "add", false, true, func() {
		a.showQuickReminder = true
	})
	y += 64
	hotkey := a.leafString("QuickReminderHotkey", "")
	hotkeyDetail := hotkey
	if hotkeyDetail == "" {
		hotkeyDetail = tr(i18n.KeyUiPagesLeavesB5561dd5)
	}
	y = a.leafEditRow(p, x, y, w, "QuickReminderHotkey",
		tr(i18n.KeyUiPagesLeavesA2c39c2d), hotkeyDetail, tr(i18n.KeyUiPagesLeaves00cf7a22), tr(i18n.KeyUiPagesLeaves76de3376))
	y = leafAction(p, x, y, w, tr(i18n.KeyUiPagesLeavesCdfefa7a), tr(i18n.KeyUiPagesLeaves717e090d), tr(i18n.KeyUiPagesIsland9c8d9980), func() {
		a.command("resetAppearance", nil)
	})
	y = leafHeading(p, tr(i18n.KeyUiPagesIslandB50d4d83), x, y, w)
	family := a.leafString("IslandFontFamily", "")
	if family == "" {
		family = tr(i18n.KeyUiFontpicker622e51a5)
	}
	// The font scope panel (132): scope chips write the local FontScope preference.
	settingCard(x, y, w, 132, s.Container)
	Label(tr(i18n.KeyUiPagesLeavesF183c20e), x+24, y+14, 14, s.OnSurface, true, w-160)
	Label(fmt.Sprintf(tr(i18n.KeyUiPagesLeaves4b7ce5fd), family), x+24, y+40, 12, s.OnSurfaceVariant, false, w-160)
	Button(p, tr(i18n.KeyUiPagesLeavesB088a371), x+w-124, y+16, 100, 34, tr(i18n.KeyUiPagesLeavesB088a371), "", false, a.Connected, func() {
		a.openFontPicker()
	})
	scopeCw := (w - 48 - 16) / 3
	for i, opt := range [][2]string{{tr(i18n.KeyUiPagesLeaves4b1dbfa0), "Island"}, {tr(i18n.KeyUiPagesLeavesF10011a2), "Center"}, {tr(i18n.KeyUiPagesLeaves94100cd7), "Both"}} {
		value := opt[1]
		Chip(p, tr(i18n.KeyUiPagesLeavesE14444e4)+opt[0], x+24+float32(i)*(scopeCw+8), y+60, scopeCw, 40, opt[0],
			a.Prefs.FontScope == value, func() {
				a.Prefs.FontScope = value
				a.savePrefs()
			})
	}
	Label(tr(i18n.KeyUiPagesLeaves7e327251), x+24, y+104, 11, s.OnSurfaceVariant, false, w-48)
	y += 148
	y = a.backupSettingsSection(p, x, y, w)
	return y
}

// ---- tab 5 · 设备连接提醒 (preferences_ui.rs extra tab 5) -------------------------------

func (a *App) devicesBody(p *Palette, x, y, w float32) float32 {
	y = leafHeading(p, tr(i18n.KeyWidgetToggleDevConnect), x, y, w)
	y = a.leafToggles(p, x, y, w, []leafToggleRow{
		{tr(i18n.KeyUiPages0da10a73), tr(i18n.KeyUiPagesLeaves8878d79e), "DeviceRemindersEnabled", true},
		{tr(i18n.KeyUiPagesLeavesC1fd45b5), tr(i18n.KeyUiPagesLeaves6b73b108), "HeadphoneConnectionRemindersEnabled", true},
		{tr(i18n.KeyUiPagesLeaves5cd096a6), tr(i18n.KeyUiPagesLeaves51eda58e), "SpeakerConnectionRemindersEnabled", true},
		{tr(i18n.KeyUiPagesLeaves57befb31), tr(i18n.KeyUiPagesLeaves34feaa17), "GamepadConnectionRemindersEnabled", true},
		{tr(i18n.KeyUiPagesLeavesBc8758b1), tr(i18n.KeyUiPagesLeavesDb5ee544), "MouseConnectionRemindersEnabled", false},
		{tr(i18n.KeyUiPagesLeavesF6dbd6e8), tr(i18n.KeyUiPagesLeavesDb5ee544), "KeyboardConnectionRemindersEnabled", false},
		{tr(i18n.KeyUiPagesLeaves7ee97790), tr(i18n.KeyUiPagesLeaves6c751920), "DeviceDisconnectRemindersEnabled", true},
	})
	y = leafAction(p, x, y, w, tr(i18n.KeyUiPagesLeaves7f91ff92), tr(i18n.KeyUiPagesLeaves99d9537f), tr(i18n.KeyUiPagesLeaves4a577b96), func() {
		a.command("devicePreview", map[string]any{"kind": "headphones", "connected": true})
	})
	y = leafAction(p, x, y, w, tr(i18n.KeyUiPagesIsland2f2987a3), tr(i18n.KeyUiPagesLeaves24aa314d), tr(i18n.KeyUiPagesLeaves9ea2c95e), func() {
		a.openSettings(130)
	})
	return y
}

// ---- tab 6 · 提醒音效 (preferences_ui.rs extra tab 6 + sound_section) ------------------

// The 12 original cues (dotisle_domain::sound_catalog::CUES): id, name, detail.
var leafSoundCues = [12][3]string{
	{"Soft", tr(i18n.KeyUiPagesLeaves072d5355), tr(i18n.KeyUiPagesLeaves1b5c86e2)},
	{"Glass", tr(i18n.KeyUiPagesLeaves3d47d695), tr(i18n.KeyUiPagesLeavesF714f446)},
	{"Bell", tr(i18n.KeyUiPagesLeavesD53a696a), tr(i18n.KeyUiPagesLeaves9ff92cf5)},
	{"Connect", tr(i18n.KeyUiPagesLeaves252ef75f), tr(i18n.KeyUiPagesLeaves3dbff6f1)},
	{"Bubble", tr(i18n.KeyUiPagesLeavesD9be7c73), tr(i18n.KeyUiPagesLeavesCa82185c)},
	{"Bloom", tr(i18n.KeyUiPagesLeaves6a8eee31), tr(i18n.KeyUiPagesLeaves33fd965e)},
	{"Ripple", tr(i18n.KeyUiPagesLeavesB6f1b62e), tr(i18n.KeyUiPagesLeavesEe7d7f71)},
	{"Breeze", tr(i18n.KeyUiPagesLeavesA9f17921), tr(i18n.KeyUiPagesLeaves4462b9b3)},
	{"Wood", tr(i18n.KeyUiPagesLeavesA1c6a9cd), tr(i18n.KeyUiPagesLeavesB15b10c8)},
	{"Rise", tr(i18n.KeyUiPagesLeavesF30e19e3), tr(i18n.KeyUiPagesLeaves4c685b08)},
	{"Drop", tr(i18n.KeyUiPagesLeaves577b417f), tr(i18n.KeyUiPagesLeavesC3dc6bdd)},
	{"Finish", tr(i18n.KeyUiPagesLeaves9b984a1d), tr(i18n.KeyUiPagesLeavesE3143779)},
}

// leafDefaultCue is sound_catalog::default_for.
func leafDefaultCue(prefix string) string {
	switch prefix {
	case "Todo":
		return "Bell"
	case "Device":
		return "Connect"
	}
	return "Soft"
}

// soundOpen keeps the accordion state (m.details); Rust defaults to all closed.
var leafSoundOpen = [3]bool{}

func (a *App) soundsBody(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	Label(tr(i18n.KeyUiPagesLeaves98d84e24), x, y+4, 13, s.OnSurfaceVariant, false, w-210)
	Button(p, tr(i18n.KeyUiPagesLeaves0dcf6f67), x+w-120, y-2, 120, 32, tr(i18n.KeyUiPagesLeaves0dcf6f67), "", true, true, func() {
		a.command("resetBuiltinSounds", nil)
	})
	y += 44
	sections := [3]struct {
		index   int
		title   string
		prefix  string
		enabled string
		kind    string
		volume  string
		path    string
		level   float64
	}{
		{0, tr(i18n.KeyUiPagesLeaves605a85c9), "Notification", "NotificationSoundEnabled", "NotificationSound",
			"NotificationVolume", "NotificationSoundPath", 35},
		{1, tr(i18n.KeyUiPagesLeaves22a30aae), "Todo", "TodoSoundEnabled", "TodoSound",
			"TodoVolume", "TodoSoundPath", 45},
		{2, tr(i18n.KeyWidgetToggleDevConnect), "Device", "DeviceSoundEnabled", "DeviceSound",
			"DeviceVolume", "DeviceSoundPath", 55},
	}
	for _, sec := range sections {
		y = a.soundSection(p, x, y, w, sec.index, sec.title, sec.prefix,
			sec.enabled, sec.kind, sec.volume, sec.path, sec.level)
	}
	return y
}

// soundSection is preferences_ui.rs sound_section verbatim: 76px header, enabled
// toggle, the 12-cue radio list, the volume range and the custom WAV editor.
func (a *App) soundSection(p *Palette, x, y, w float32, index int,
	title, prefix, enabled, kind, volume, path string, level float64) float32 {
	s := &p.Scheme
	open := leafSoundOpen[index]
	current := a.leafString(kind, leafDefaultCue(prefix))
	customPath := a.leafString(path, "")
	custom := customPath != "" && a.leafString(prefix+"SoundSource", "") != "Builtin"
	cueName := leafSoundCues[0][1]
	for _, cue := range leafSoundCues {
		if cue[0] == current {
			cueName = cue[1]
			break
		}
	}
	previewCommand := "soundPreview"
	if prefix == "Device" {
		previewCommand = "deviceSoundPreview"
	}
	previewValue := func(kindID string) map[string]any {
		value := map[string]any{"todo": prefix == "Todo"}
		if kindID != "" {
			value["kind"] = kindID
		}
		return value
	}
	ink := s.OnSurface
	if open {
		ink = s.OnSecondaryContainer
	}
	// Header: panel + hit area + title + detail + expand hint + preview button.
	settingCard(x, y, w, 76, func() uint32 {
		if open {
			return s.SecondaryContainer
		}
		return s.Container
	}())
	headerHit := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w-100), style.Height(76), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiPagesLeaves2f116b7d) + title)
	hoverLayer(&headerHit, style.Transparent, ink, true)
	// TODO(mygo 1.0): this handler changes leafSoundOpen[index], which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
	headerHit.OnClick(func() {
		leafSoundOpen[index] = !leafSoundOpen[index]
	})
	Label(title, x+24, y+14, 14, ink, true, w-250)
	volumeNow := math.Round(a.leafFloat(volume, level))
	Label(fmt.Sprintf("%s · %d%%", func() string {
		if custom {
			return tr(i18n.KeyUiPagesLeaves64becc25)
		}
		return cueName
	}(), int(volumeNow)), x+24, y+40, 12, ink, false, w-250)
	expand := tr(i18n.KeyUiPagesLeavesDd079c0d)
	if open {
		expand = tr(i18n.KeyUiPagesLeavesCc33110c)
	}
	Label(expand, x+w-150, y+29, 12, ink, false, 50)
	Button(p, tr(i18n.KeyUiPagesLeaves854b122e)+title, x+w-86, y+22, 68, 32, tr(i18n.KeyUiPagesLeaves854b122e), "", true, true, func() {
		a.command(previewCommand, previewValue(""))
	})
	y += 88
	if !open {
		return y + 12
	}
	// 启用提示音 toggle.
	y = a.leafToggles(p, x, y, w, []leafToggleRow{
		{tr(i18n.KeyUiPagesLeaves339335df), tr(i18n.KeyUiPagesLeaves5f373523), enabled, true},
	})
	// The 12-cue list: 12*56+16 panel with 52px rows and the radio circles.
	listH := float32(len(leafSoundCues))*56 + 16
	settingCard(x, y, w, listH, s.Container)
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i, cue := range leafSoundCues {
		rowY := y + 8 + float32(i)*56
		selected := !custom && current == cue[0]
		rowInk := s.OnSurface
		if selected {
			rowInk = s.OnSecondaryContainer
			// TODO(mygo 1.0): .Top(rowY) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(s.SecondaryContainer)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(x+8), style.Top(rowY), style.Width(w-16), style.Height(52), style.Radius(16), style.Background(Col(s.SecondaryContainer)))
		}
		cueID := cue[0]
		// The hit layer spans the row like the selected background; the 试听 button
		// is built after it, so it stays on top and keeps its own click target.
		// TODO(mygo 1.0): .Top(rowY) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		rowHit := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x+8), style.Top(rowY), style.Width(w-16), style.Height(52), style.Radius(16), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiPagesLeaves509f1be0) + cue[1])
		hoverLayer(&rowHit, style.Transparent, rowInk, true)
		rowHit.OnClick(func() {
			a.command("soundSelect", map[string]any{"category": prefix, "source": "Builtin", "kind": cueID})
		})
		// Radio: outer 9px ring, inner 4px dot when selected else 7px container.
		radioY := rowY + 26
		// TODO(mygo 1.0): .Top(radioY - 9) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(func() style.Color { if selected { return Col(s.Primary) }; return Col(s.Outline) }()) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+32-9), style.Top(radioY-9), style.Width(18), style.Height(18), style.Radius(9), style.Background(func() style.Color {
			if selected {
				return Col(s.Primary)
			}
			return Col(s.Outline)
		}()))
		innerR := float32(7)
		innerRGB := s.Container
		if selected {
			innerR = 4
			innerRGB = s.OnPrimary
		}
		// TODO(mygo 1.0): .Top(radioY - innerR) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(innerRGB)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+32-innerR), style.Top(radioY-innerR), style.Width(2*innerR), style.Height(2*innerR), style.Radius(innerR), style.Background(Col(innerRGB)))
		Label(cue[1], x+54, rowY+7, 14, rowInk, true, w-200)
		Label(cue[2], x+54, rowY+29, 11, rowInk, false, w-200)
		Button(p, tr(i18n.KeyUiPagesLeaves67472ea1)+cue[1], x+w-92, rowY+7, 68, 38, tr(i18n.KeyUiPagesLeaves854b122e), "", true, true, func() {
			a.command(previewCommand, previewValue(cueID))
		})
	}
	y += listH + 16
	// 音量 range.
	y = a.leafRange(p, x, y, w, tr(i18n.KeyWidgetAudioVolume), volume, level, 0, 100, "%", func(v float64) {
		a.pushNative(volume, int(v))
	})
	// 自定义 WAV editor (Action::EditSetting on the path key).
	wavDetail := customPath
	if wavDetail == "" {
		wavDetail = tr(i18n.KeyUiPagesLeavesB6d2939a)
	}
	y = a.leafEditRow(p, x, y, w, path, tr(i18n.KeyUiPagesLeaves64becc25), wavDetail, tr(i18n.KeyUiPagesLeaves7900aa01), tr(i18n.KeyUiPagesLeavesEb3c444a))
	if customPath != "" {
		Button(p, tr(i18n.KeyUiPagesLeaves57deda2e)+title, x, y, leafMinF(w, 220), 40, tr(i18n.KeyUiPagesLeaves09d7a233), "", true, true, func() {
			a.command("soundSelect", map[string]any{"category": prefix, "source": "Custom"})
		})
		y += 56
	}
	return y + 12
}

func leafMinF(a, b float32) float32 {
	if a < b {
		return a
	}
	return b
}

// ---- tab 7 · 按应用提醒 (preferences_ui.rs extra tab 7) ---------------------------------

func (a *App) appRulesBody(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	y = leafHeading(p, tr(i18n.KeyUiPages61074587), x, y, w)
	y = a.leafToggles(p, x, y, w, []leafToggleRow{
		{tr(i18n.KeyUiPagesLeaves75cf9eff), tr(i18n.KeyUiPagesLeavesBd0a3b3d), "AppEntryRemindersEnabled", false},
		{tr(i18n.KeyUiPagesLeaves17d74f32), tr(i18n.KeyUiPagesLeavesBdb30d3b), "AppUsageRemindersEnabled", false},
	})
	// TODO: Action::EditRule(None) opens the 新建应用提醒 dialog (name, path, message,
	// cooldown and threshold fields, trigger chip, appRuleSave); the dialog flow
	// lands before this button can work.
	Button(p, tr(i18n.KeyUiPagesDialogsBc95f6f3), x, y, 176, 44, tr(i18n.KeyUiPagesDialogsBc95f6f3), "add", false, true, func() {
		a.ruleEditID = ""
		a.showRuleDialog = true
	})
	y += 64
	rules, _ := a.State["appRules"].([]any)
	for _, item := range rules {
		rule, _ := item.(map[string]any)
		if rule == nil {
			continue
		}
		id := leafStr(rule["id"], "")
		enabled := rule["enabled"] == true
		settingCard(x, y, w, 164, s.Container)
		Label(leafStr(rule["name"], tr(i18n.KeyUiPagesLeaves4cc1abfd)), x+24, y+14, 18, s.OnSurface, true, w-260)
		Label(leafStr(rule["message"], ""), x+24, y+46, 13, s.OnSurfaceVariant, false, w-48)
		Label(leafStr(rule["executablePath"], ""), x+24, y+74, 11, s.OnSurfaceVariant, false, w-48)
		// Action::EditRule(Some(id)): the rule dialog pre-fills from this row.
		Button(p, tr(i18n.KeyUiPagesLeaves13794d21)+id, x+24, y+110, 100, 36, tr(i18n.KeyIslandAiEdit), "", true, true, func() {
			a.ruleEditID = id
			a.showRuleDialog = true
		})
		action, label := "enable", tr(i18n.KeyUiModulesHubD4e9ca3d)
		if enabled {
			action, label = "disable", tr(i18n.KeyUiPagesLeavesD989e551)
		}
		revision := rule["revision"]
		Button(p, label+tr(i18n.KeyUiPagesLeavesEd904c68)+id, x+136, y+110, 120, 36, label, "", true, true, func() {
			a.command("appRuleAction", map[string]any{"id": id, "action": action, "revision": revision})
		})
		y += 180
	}
	return y
}

// ---- tab 8 · 计时与待办偏好 (preferences_ui.rs extra tab 8) ------------------------------

func (a *App) focusPrefsBody(p *Palette, x, y, w float32) float32 {
	y = leafHeading(p, tr(i18n.KeyUiPagesLeavesA5d2c0a9), x, y, w)
	y = a.leafToggles(p, x, y, w, []leafToggleRow{
		{tr(i18n.KeyUiPagesLeavesB081bb22), tr(i18n.KeyUiPagesLeavesEc41b0e6), "TodoRemindersEnabled", true},
		{tr(i18n.KeyUiPagesLeaves3d1818ac), tr(i18n.KeyUiPagesLeaves60763fd7), "TodoIslandEnabled", true},
		{tr(i18n.KeyUiPagesLeaves2477d23c), tr(i18n.KeyUiPagesLeaves1e09d4ba), "FocusCountUp", false},
		{tr(i18n.KeyUiPagesLeaves78a7f61c), tr(i18n.KeyUiPagesLeavesA53705c7), "FocusPauseOnLock", false},
	})
	return a.islandColorRow(p, x, y, w, tr(i18n.KeyUiPagesLeaves0eb6927c), "TodoDefaultColor", "#F3D79B")
}

// ---- tab 9 · 模块管理 (module_management.rs render) --------------------------------------

// The 15 internal modules (dotisle_module_api::MODULES): id, label.
var leafModules = [15][2]string{
	{"core", tr(i18n.KeyUiPagesLeaves0bbd3fc6)}, {"desktop", tr(i18n.KeyUiPagesLeaves8e246514)}, {"focus", tr(i18n.KeyUiPagesLeavesA031a40b)},
	{"todos", tr(i18n.KeyUiPagesLeavesD1dd8182)}, {"music", tr(i18n.KeyUiPagesLeaves0bc0997b)}, {"lyrics", tr(i18n.KeyUiPagesLeavesD263b1a9)},
	{"notifications", tr(i18n.KeyUiPagesLeaves18d4c712)}, {"history", tr(i18n.KeyUiPagesLeaves95d01541)}, {"automation", tr(i18n.KeyUiPagesLeavesE09c5a71)},
	{"devices", tr(i18n.KeyUiPages0da10a73)}, {"osd", tr(i18n.KeyUiPagesIsland2f2987a3)}, {"sound", tr(i18n.KeyUiPagesLeaves505e64c2)},
	{"widgets", tr(i18n.KeyUiCoui204c54093a)}, {"themes", tr(i18n.KeyUiPagesLeaves72b8407a)}, {"glow", tr(i18n.KeyUiPagesLeaves3c58bb98)},
}

// leafModuleVersion reads the module version from the moduleManagement snapshot,
// falling back to the moduleVersions map, then the Rust placeholder text.
func (a *App) leafModuleVersion(id string) string {
	if state, ok := a.State["moduleManagement"].(map[string]any); ok {
		if items, ok := state["items"].([]any); ok {
			for _, item := range items {
				if m, ok := item.(map[string]any); ok && m["id"] == id {
					if v, ok := m["version"].(string); ok && v != "" {
						return v
					}
				}
			}
		}
	}
	if versions, ok := a.State["moduleVersions"].(map[string]any); ok {
		if v, ok := versions[id].(string); ok && v != "" {
			return v
		}
	}
	return tr(i18n.KeyUiPagesLeaves94e0d116)
}

func (a *App) moduleManagerBody(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	state, _ := a.State["moduleManagement"].(map[string]any)
	if state == nil {
		state = map[string]any{}
	}
	phase := leafStr(state["phase"], "idle")
	busy := phase == "checking" || phase == "applying"
	staged := phase == "staged"
	Label(tr(i18n.KeyUiPagesLeaves92cc312d), x, y, 19, s.OnSurface, true, w)
	y += 34
	Label(tr(i18n.KeyUiPagesLeaves3c6eaf38), x, y, 12, s.OnSurfaceVariant, false, w)
	y += 32
	settingCard(x, y, w, 132, s.Container)
	Label(leafStr(state["message"], tr(i18n.KeyUiPagesLeaves9d4a45cd)), x+20, y+16, 13, s.OnSurface, true, w-40)
	Button(p, tr(i18n.KeyUiPagesLeaves145ffc0e), x+20, y+66, 142, 42, tr(i18n.KeyUiPagesLeaves145ffc0e), "", !busy, !busy, func() {
		a.command("moduleRefresh", nil)
	})
	Button(p, tr(i18n.KeyUiPagesLeaves8cbb7981), x+178, y+66, 154, 42, tr(i18n.KeyUiPagesLeaves8cbb7981), "", staged, staged, func() {
		a.command("moduleApply", map[string]any{"callerSettingsPid": os.Getpid()})
	})
	Button(p, tr(i18n.KeyUiPagesLeaves807956f3), x+348, y+66, 142, 42, tr(i18n.KeyUiPagesLeaves807956f3), "", staged, staged, func() {
		a.command("moduleCancel", nil)
	})
	y += 152
	for _, mod := range leafModules {
		id := mod[0]
		settingCard(x, y, w, 112, s.Container)
		Label(mod[1], x+20, y+15, 17, s.OnSurface, true, w-365)
		Label(fmt.Sprintf("dotisle_%s.dll · %s · API 1", id, a.leafModuleVersion(id)),
			x+20, y+55, 12, s.OnSurfaceVariant, false, w-365)
		// platform::choose_module: native file dialog, then moduleStage {"id","path"}.
		Button(p, tr(i18n.KeyUiPagesLeavesC381ffe0)+id, x+w-324, y+34, 142, 42, tr(i18n.KeyUiPagesLeavesAd981476), "", !busy, !busy, func() {
			a.pickModuleDLL(id)
		})
		Button(p, tr(i18n.KeyUiPagesLeavesFb5a7208)+id, x+w-166, y+34, 146, 42, tr(i18n.KeyUiPagesLeavesFb5a7208), "", !busy, !busy, func() {
			a.command("moduleRollback", map[string]any{"id": id})
		})
		y += 128
	}
	return y
}
