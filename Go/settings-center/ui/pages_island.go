// The island settings body (island_settings.rs), tabs 128–134. Shared row builders
// mirror the Rust helpers: heading (+44), toggle panels (76 per row + 12), choice
// panels (108), range panels (96), color rows (74).
package ui

import (
	"fmt"
	"math"
	"slices"
	"strings"

	"dotisle/settings/prefs"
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

// islandRangeCommitPayload 将滑块提交值映射为规范契约键；Motion* / Spring* 以标准嵌套 Motion 对象提交，不再下发废弃扁平旧键。
func islandRangeCommitPayload(key string, val float64) (string, any) {
	if field, ok := strings.CutPrefix(key, "Motion"); ok && field != "" {
		return "Motion", map[string]any{field: val}
	}
	if field, ok := strings.CutPrefix(key, "Spring"); ok && field != "" {
		return "Motion", map[string]any{"Spring": map[string]any{field: val}}
	}
	return key, val
}

// islandRange shows the value under the knob while it is being dragged.
type islandRangeSpec struct {
	title, key    string
	def, min, max float64
	unit          string
}

func (a *App) islandRange(p *Palette, x, y, w float32, title, key string, def, min, max float64, unit string) float32 {
	return a.islandRanges(p, x, y, w, islandRangeSpec{title, key, def, min, max, unit})
}

// islandRanges puts related sliders into one card.
func (a *App) islandRanges(p *Palette, x, y, w float32, rows ...islandRangeSpec) float32 {
	t := theme60(p)
	const pad, rowH = themes.CardPad60, themes.RowHeight56
	card60(&t, x, y, w, rowH*float32(len(rows)), 0)
	for i, row := range rows {
		value := a.islandFloat(row.key, row.def)
		fraction := (value - row.min) / (row.max - row.min)
		if st := sliderDrags[row.key]; st != nil && math.Abs(st.frac-clamp01(fraction)) > 1e-6 {
			value = row.min + st.frac*(row.max-row.min)
		}
		text := fmt.Sprintf("%.0f %s", value, row.unit)
		if row.max-row.min <= 5 {
			text = trimFloat(value) + " " + row.unit
		}
		if i > 0 {
			rule60(&t, x+pad, y, w-2*pad)
		}
		rangeLine60(&t, x, y, w, row.title, text, func(x, y, w float32) {
			Slider(p, row.key, x, y, w, 28, fraction, true, func(f float64) {
				commitKey, commitVal := islandRangeCommitPayload(row.key, islandRangeCommitValue(row.min, row.max, f))
				a.pushNative(commitKey, commitVal)
			})
		})
		y += rowH
	}
	return y + themes.CardGap60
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
	fontSize := prefs.CanonicalNumericBounds["FontSize"]
	if a.Shell60 && a.Page == PageIsland60 {
		t := theme60(p)
		const pad = themes.CardPad60
		inner := w - 2*pad

		// 精简为一张「尺寸与字体」卡片：默认只露 3 个高频项（自动伸缩、歌词字号、字体），宽度微调按需展开
		extraRows := 0
		if a.appearanceWidthExpanded60 {
			extraRows = 2
		}
		cardH := 46 + float32(3+extraRows)*themes.RowHeight56
		card60(&t, x, y, w, cardH, themes.RadiusCard60)
		cur := cardHead60(&t, "sliders", "尺寸与字体", x, y, w)
		widthToggleText := boolText(a.appearanceWidthExpanded60, "收起宽度微调", "微调宽度")
		Button60(&t, "appearance-width-toggle", x+w-pad-92, y+8, 92, 30, widthToggleText, "", ButtonKindText, true, func() {
			a.appearanceWidthExpanded60 = !a.appearanceWidthExpanded60
			a.requestRebuild()
		})
		if a.appearanceWidthExpanded60 {
			Button60(&t, "恢复尺寸", x+w-pad-200, y+8, 102, 30, "恢复紧凑尺寸", "", ButtonKindText, true, func() {
				a.command("resetAppearance", nil)
			})
		}

		// 行 1：自动伸缩开关
		autoW := a.islandBool("AutoCompactWidth", true)
		cur = SettingRow60(&t, x+pad, cur, inner, "随歌词调整灵动岛宽度", "根据当前歌词和译文自动伸缩；关闭后使用固定宽度。", true, func(rx, ry, rh float32) {
			toggle60(&t, rx-36, ry+(rh-24)/2, autoW, func() { a.pushNative("AutoCompactWidth", !autoW) }).Label("AutoCompactWidth")
		})
		if a.appearanceWidthExpanded60 {
			for _, row := range []islandRangeSpec{
				{"基础宽度", "CompactWidth", 260, 180, 420, "px"},
				{"自适应宽度上限", "AutoCompactMaxWidth", 420, 260, 600, "px"},
			} {
				value := a.islandFloat(row.key, row.def)
				fraction := (value - row.min) / (row.max - row.min)
				if st := sliderDrags[row.key]; st != nil && math.Abs(st.frac-clamp01(fraction)) > 1e-6 {
					value = row.min + st.frac*(row.max-row.min)
				}
				rangeLine60(&t, x, cur, w, row.title, fmt.Sprintf("%.0f %s", value, row.unit), func(sx, sy, sw float32) {
					Slider(p, row.key, sx, sy, sw, 28, fraction, true, func(f float64) {
						commitKey, commitVal := islandRangeCommitPayload(row.key, islandRangeCommitValue(row.min, row.max, f))
						a.pushNative(commitKey, commitVal)
					})
				})
				cur += themes.RowHeight56
				rule60(&t, x+pad, cur, inner)
			}
		}

		// 行 2：歌词字号（高频核心滑块）
		fsVal := a.islandFloat("FontSize", fontSize.Fallback)
		fsFrac := (fsVal - fontSize.Min) / (fontSize.Max - fontSize.Min)
		if st := sliderDrags["FontSize"]; st != nil && math.Abs(st.frac-clamp01(fsFrac)) > 1e-6 {
			fsVal = fontSize.Min + st.frac*(fontSize.Max-fontSize.Min)
		}
		rangeLine60(&t, x, cur, w, "歌词字号", fmt.Sprintf("%.0f px", fsVal), func(sx, sy, sw float32) {
			Slider(p, "FontSize", sx, sy, sw, 28, fsFrac, true, func(f float64) {
				commitKey, commitVal := islandRangeCommitPayload("FontSize", islandRangeCommitValue(fontSize.Min, fontSize.Max, f))
				a.pushNative(commitKey, commitVal)
			})
		})
		cur += themes.RowHeight56
		rule60(&t, x+pad, cur, inner)

		// 行 3：显示字体（单行直达，彻底去掉笨重大灰框）
		family := a.islandString("IslandFontFamily", defaultIslandFont)
		familyLabel := "默认字体"
		if family != defaultIslandFont {
			familyLabel = family
		}
		SettingRow60(&t, x+pad, cur, inner, "灵动岛字体", familyLabel+" · 春夏秋冬", false, func(rx, ry, rh float32) {
			bx := rx
			if family != defaultIslandFont {
				Button60(&t, "恢复默认字体", bx-74, ry+(rh-30)/2, 74, 30, "恢复默认", "", ButtonKindText, true, func() {
					a.pushNative("IslandFontFamily", defaultIslandFont)
				})
				bx -= 78
			}
			Button60(&t, "更改字体", bx-96, ry+(rh-30)/2, 96, 30, "更改字体", "", ButtonKindSecondary, true, func() {
				a.openFontPicker()
			})
		})
		return y + cardH + themes.CardGap60
	}

	y = a.islandToggles(p, x, y, w, []islandToggleRow{{
		"随歌词调整灵动岛宽度", "根据当前歌词和译文自动伸缩；关闭后使用固定宽度。", "AutoCompactWidth", true}})
	if !a.Shell60 {
		y = a.islandHeading(p, "音乐展开排版", x, y, w)
		Label("音乐布局 · 光屿画廊（固定）", x, y-4, 12, p.Scheme.OnSurfaceVariant, false, w-8)
		y += 26
	}
	y = a.islandHeading(p, "胶囊尺寸", x, y, w)
	y = a.islandRanges(p, x, y, w,
		islandRangeSpec{"基础宽度", "CompactWidth", 260, 180, 420, "px"},
		islandRangeSpec{"自适应宽度上限", "AutoCompactMaxWidth", 420, 260, 600, "px"},
		islandRangeSpec{"歌词字号", "FontSize", fontSize.Fallback, fontSize.Min, fontSize.Max, "px"},
	)
	Button(p, "推荐字号", x, y, 180, 34, "应用 V3 推荐字号 · 14", "", true, true, func() {
		a.pushNative("FontSize", 14.0)
	})
	Button(p, "恢复尺寸", x+192, y, 140, 34, "恢复紧凑尺寸", "", true, true, func() {
		a.command("resetAppearance", nil)
	})
	y += 64
	y = a.islandHeading(p, "字体", x, y, w)
	family := a.islandString("IslandFontFamily", defaultIslandFont)
	familyLabel := "默认字体"
	if family != defaultIslandFont {
		familyLabel = family
	}
	settingCard(x, y, w, 150, p.Scheme.Container)
	Label("灵动岛字体", x+24, y+14, 15, p.Scheme.OnSurface, true, 200)
	Label(familyLabel, x+w-262, y+14, 12, p.Scheme.OnSurfaceVariant, false, 240)
	// TODO(mygo 1.0): .Background(Col(p.Scheme.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x+24), mygostyle.Top(y+42), mygostyle.Width(w-48), mygostyle.Height(40), mygostyle.Radius(10), mygostyle.Background(Col(p.Scheme.High))).Children(func() {
		CenteredText("The quick brown fox · 春夏秋冬", x, 0, w-48, 40, 18, p.Scheme.OnSurface, false)
	})
	Button(p, "更改字体", x+24, y+94, 150, 42, "更改字体", "search", true, true, func() {
		a.openFontPicker()
	})
	if family != defaultIslandFont {
		Button(p, "恢复默认字体", x+184, y+94, 150, 42, "恢复默认", "", true, true, func() {
			a.pushNative("IslandFontFamily", defaultIslandFont)
		})
	}
	y += 166
	y = a.islandToggles(p, x, y, w, []islandToggleRow{{
		"计时数字等宽", "灵动岛与桌面组件的番茄钟、倒计时和秒表使用等宽数字，秒数跳动时不抖动。", "TimerMonoDigits", true}})
	if a.Shell60 {
		return y // Lyric content is set under 音乐与歌词, its effects under 动效.
	}
	y = a.islandHeading(p, "歌词显示", x, y, w)
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{"逐字高亮", "跟随演唱进度点亮原文。", "WordHighlight", true},
		{"经典胶囊显示翻译", "收起时在原文下方显示译文。", "CompactTranslation", true},
		{"中文双行", "没有翻译时显示下一句。", "ChineseTwoLine", true},
		{"展开卡片显示翻译", "展开后优先显示可用译文。", "Translation", true},
		{"显示译按钮", "在展开卡片的歌词旁显示语言切换按钮。", "TranslationButton", true},
	})
	return y
}

// islandTabMaterial is tab 129: 材质与取色.
func (a *App) islandTabMaterial(p *Palette, x, y, w float32) float32 {
	return a.islandMaterialDetails60(p, x, a.islandColors60(p, x, y, w), w)
}

// islandColors60 chooses where the island takes its colors from.
func (a *App) islandColors60(p *Palette, x, y, w float32) float32 {
	if a.Shell60 && a.Page == PageIsland60 {
		t := theme60(p)
		const pad = themes.CardPad60
		inner := w - 2*pad
		srcVal := a.islandString("IslandColorSource", "Content")
		rows := []islandToggleRow{
			{"胶囊动态色彩", "收起时的胶囊本体随选定色源变色。", "CoverBackground", false},
			{"展开卡片动态色彩", "展开卡片与进度条跟随选定色源。", "ExpandedMonetEnabled", true},
		}
		showSeed := srcVal == "Custom"
		const srcRowH float32 = themes.RowHeight56
		seedRowH := float32(0)
		if showSeed {
			seedRowH = themes.RowHeight56
		}
		cardH := 46 + srcRowH + seedRowH + float32(len(rows))*themes.RowHeight56
		card60(&t, x, y, w, cardH, themes.RadiusCard60)
		cur := cardHead60(&t, "palette", "动态色彩", x, y, w)

		srcKeys := []string{"Content", "System", "Custom"}
		srcIdx := 0
		for i, k := range srcKeys {
			if k == srcVal {
				srcIdx = i
			}
		}
		segW := min(float32(246), inner*0.52)
		label60("灵动岛颜色来源", x+pad, cur+(srcRowH-19)/2, themes.TypeBodyStrong60.Size, t.text, 500, inner-segW-16)
		segmented60(&t, []string{"专辑封面", "系统强调色", "自选主色"}, x+w-pad-segW, cur+(srcRowH-34)/2, segW, 34, srcIdx, func(i int) {
			a.pushNative("IslandColorSource", srcKeys[i])
		})
		cur += srcRowH
		rule60(&t, x+pad, cur, inner)

		if showSeed {
			seedStr := a.islandString("IslandDynamicSeedColor", "#A9E6CD")
			seedHex, ok := parseHexColor(seedStr)
			if !ok {
				seedHex = 0xA9E6CD
			}
			label60("灵动岛主色", x+pad, cur+8, themes.TypeBodyStrong60.Size, t.text, 500, inner-170)
			label60("点击右侧挑选自定义强调色", x+pad, cur+30, themes.TypeCaption60.Size, t.secondary, 400, inner-170)
			ui.Box().Style(
				mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x+w-pad-146), mygostyle.Top(cur+(seedRowH-22)/2),
				mygostyle.Width(22), mygostyle.Height(22), mygostyle.Radius(11),
				mygostyle.Background(Col(seedHex)), mygostyle.BorderWidth(1), hairline60(&t),
			).IgnoreInput(true)
			entry := Button60(&t, "选主色", x+w-pad-116, cur+(seedRowH-30)/2, 116, 30, "选择主色", "", ButtonKindSecondary, true, func() {
				a.openPicker("IslandDynamicSeedColor", "灵动岛动态主色", hexValue(seedStr), 0xA9E6CD)
			})
			entry.Label("选主色")
			a.anchorPicker(entry, "IslandDynamicSeedColor")
			cur += seedRowH
			rule60(&t, x+pad, cur, inner)
		}

		for i, row := range rows {
			on := a.islandBool(row.key, row.def)
			cur = SettingRow60(&t, x+pad, cur, inner, row.title, row.detail, i < len(rows)-1, func(rx, ry, rh float32) {
				toggle60(&t, rx-36, ry+(rh-24)/2, on, func() { a.pushNative(row.key, !on) }).Label(row.key)
			})
		}
		return y + cardH + themes.CardGap60
	}

	y = a.islandHeading(p, "动态色彩", x, y, w)
	y = a.islandChoices(p, x, y, w, "灵动岛颜色来源", "IslandColorSource", "Content",
		[][2]string{{"专辑封面", "Content"}, {"系统强调色", "System"}, {"自选主色", "Custom"}})
	entry := Button(p, "选主色", x, y, 160, 34, "选择灵动岛主色", "", true, true, func() {
		current := hexValue(a.islandString("IslandDynamicSeedColor", "#A9E6CD"))
		a.openPicker("IslandDynamicSeedColor", "灵动岛动态主色", current, 0xA9E6CD)
	})
	a.anchorPicker(entry, "IslandDynamicSeedColor")
	y += 64
	rows := []islandToggleRow{
		{"胶囊动态色彩", "让收起时的胶囊本体随选定色源变色，不影响展开卡片。", "CoverBackground", false},
		{"展开卡片动态色彩", "卡片和播放进度条跟随选定色源；关闭后进度条使用展开卡片组件色。", "ExpandedMonetEnabled", true},
		{"歌词进度涂色", "跟随演唱进度填充原文歌词。", "WordHighlight", true},
		{"歌词填色动态色彩", "开启后用专辑封面强调色点亮已唱歌词；默认关闭并使用纯净高光白。", "LyricColorFromCover", false},
		{"封面磨砂叠层", "在晶透玻璃 / 莫奈毛玻璃展开卡片中叠加氛围色场封面。", "ExpandedCoverOverlay", false},
	}
	if a.Shell60 {
		rows = slices.DeleteFunc(rows, func(row islandToggleRow) bool {
			return row.key == "WordHighlight" || row.key == "LyricColorFromCover"
		})
	}
	return a.islandToggles(p, x, y, w, rows)
}

// islandMaterialDetails60 sets each surface on its own.
func (a *App) islandMaterialDetails60(p *Palette, x, y, w float32) float32 {
	if a.Shell60 && a.Page == PageIsland60 {
		y = a.islandHeading(p, "排版与氛围细节", x, y, w)
		y = a.islandToggles(p, x, y, w, []islandToggleRow{
			{"计时数字等宽", "番茄钟、倒计时和秒表使用等宽数字，跳秒不抖动。", "TimerMonoDigits", true},
			{"封面磨砂叠层", "在晶透玻璃 / 莫奈毛玻璃展开卡片中叠加氛围色场封面。", "ExpandedCoverOverlay", false},
		})
	}
	y = a.islandHeading(p, "固定颜色", x, y, w)
	y = a.islandColorRow(p, x, y, w, "展开卡片文字", "ExpandedTextColor", "#FFFFFF")
	y = a.islandColorRow(p, x, y, w, "展开卡片组件", "ExpandedComponentColor", "#A9E6CD")
	y = a.islandColorRow(p, x, y, w, "歌词进度高亮", "LyricProgressColor", "#DDF6FF")
	y = a.islandHeading(p, "卡片与弹窗材质", x, y, w)
	materialSettings := migrateIslandMaterialSettings60(a.settings())
	surfaceRows := []struct{ title, detail, key, def string }{
		{"经典胶囊", "收起态与常驻胶囊材质", "ClassicCapsuleMaterial", islandMaterialDefaults60["ClassicCapsuleMaterial"]},
		{"展开卡片", "音乐与工作台展开面板材质", "IslandMaterial", islandMaterialDefaults60["IslandMaterial"]},
		{"弹窗与提醒", "通知、系统提示与验证码卡片材质", "PopupMaterial", islandMaterialDefaults60["PopupMaterial"]},
	}
	if a.Shell60 && a.Page == PageIsland60 {
		t := theme60(p)
		const pad, rowH, pickerW = themes.CardPad60, themes.RowHeight56, float32(152)
		inner := w - 2*pad
		card60(&t, x, y, w, float32(len(surfaceRows))*rowH, themes.RadiusCard60)
		cur := y
		for i, row := range surfaceRows {
			row := row
			if i > 0 {
				rule60(&t, x+pad, cur, inner)
			}
			selected := materialSelectedValue60(materialSettings, row.key, row.def)
			label60(row.title, x+pad, cur+8, themes.TypeBodyStrong60.Size, t.text, 500, inner-pickerW-16)
			label60(row.detail, x+pad, cur+30, themes.TypeCaption60.Size, t.secondary, 400, inner-pickerW-16)
			a.popoverMenu60("mat-surface-"+row.key, materialTitle60(selected), row.title+"材质", func(menu *ui.Menu) {
				for _, opt := range materialOptions {
					opt := opt
					menu.Item(opt[0]).Checked(selected == opt[1]).OnClick(func() {
						a.pushNative(row.key, opt[1])
					})
				}
			}).Style(
				mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x+w-pad-pickerW), mygostyle.Top(cur+13),
				mygostyle.Width(pickerW), mygostyle.Height(30),
			)
			cur += rowH
		}
		y += float32(len(surfaceRows))*rowH + themes.CardGap60
	} else {
		for _, row := range surfaceRows {
			y = a.islandMaterialChoices(p, materialSettings, x, y, w, row.title, row.key, row.def)
		}
	}
	y = a.islandHeading(p, "灵动岛透明度", x, y, w)
	opacityBound := prefs.CanonicalNumericBounds["IslandOpacity"]
	y = a.islandRange(p, x, y, w, "灵动岛整体透明度", "IslandOpacity", opacityBound.Fallback, opacityBound.Min, opacityBound.Max, "%")
	y = a.islandHeading(p, "亚克力叠层", x, y, w)
	y = a.islandRanges(p, x, y, w,
		islandRangeSpec{"展开卡片磨砂", "AcrylicCardFrost", 40, 0, 100, "%"},
		islandRangeSpec{"展开卡片叠层强度", "AcrylicCardOpacity", 60, 0, 100, "%"},
		islandRangeSpec{"胶囊磨砂", "AcrylicCapsuleFrost", 40, 0, 100, "%"},
		islandRangeSpec{"胶囊叠层强度", "AcrylicCapsuleOpacity", 0, 0, 100, "%"},
	)
	return y
}

// islandTabGestures is tab 130: 交互与系统提示.
func (a *App) islandTabGestures(p *Palette, x, y, w float32) float32 {
	return a.islandResidentBody60(p, x, a.islandInteractionBody60(p, x, y, w), w)
}

// islandInteractionBody60 covers how the island reacts to the pointer and when it hides.
func (a *App) islandInteractionBody60(p *Palette, x, y, w float32) float32 {
	if a.Shell60 && a.Page == PageIsland60 {
		t := theme60(p)
		const pad = themes.CardPad60
		inner := w - 2*pad

		// 卡片 1：展开与手势（高频 5 项合一卡，告别多头拆卡）
		y = a.islandToggles(p, x, y, w, []islandToggleRow{
			{"悬停展开", "鼠标经过胶囊时自动展开。", "HoverExpand", false},
			{"点击任意区域展开", "点击胶囊主体即可展开当前活动或工作台。", "ClickAnywhereExpand", true},
			{"鼠标滚轮切换活动", "在胶囊或卡片上滚动滚轮，切换音乐、计时与待办。", "SwipeActivities", true},
			{"暂停音乐后隐藏", "有计时器或开启常驻时继续保持显示。", "HideWhenPaused", true},
			{"始终置顶", "保持在窗口最前且不抢占键盘焦点。", "AlwaysOnTop", true},
		})

		// 卡片 2：系统状态提示（开关 + 仅开启时展示提示位置）
		hintsOn := a.islandBool("SystemStateHintsEnabled", true)
		hintCardH := float32(themes.RowHeight56)
		if hintsOn {
			hintCardH += generalChoiceH60(w, 2)
		}
		card60(&t, x, y, w, hintCardH, themes.RadiusCard60)
		cur := SettingRow60(&t, x+pad, y, inner, "系统状态提示", "大小写锁定、数字锁定、麦克风静音与触控板提示。", hintsOn, func(rx, ry, rh float32) {
			toggle60(&t, rx-36, ry+(rh-24)/2, hintsOn, func() { a.pushNative("SystemStateHintsEnabled", !hintsOn) }).Label("SystemStateHintsEnabled")
		})
		if hintsOn {
			generalChoice60(&t, x, cur, w, "提示位置", [][2]string{{"灵动岛内", "Island"}, {"屏幕下方", "Bottom"}}, a.islandString("SystemStateHintPlacement", "Island"), false, func(value string) {
				a.pushNative("SystemStateHintPlacement", value)
			})
		}
		y += hintCardH + themes.CardGap60

		// 折叠抽屉：隐藏与进阶交互（低频项默认收起，保持页面一屏清爽）
		card60(&t, x, y, w, themes.RowHeight56, themes.RadiusCard60)
		y = generalAction60(&t, x, y, w, "隐藏与进阶交互", "隐藏后样式、触边唤出、自由悬浮与点击封面打开播放器。", boolText(a.interactionMoreOpen60, "收起更多", "展开更多"), ButtonKindSecondary, true, func() {
			a.interactionMoreOpen60 = !a.interactionMoreOpen60
			a.requestRebuild()
		}) + themes.CardGap60
		if a.interactionMoreOpen60 {
			y = a.islandChoices(p, x, y, w, "隐藏后显示", "HiddenDisplay", "Strip",
				[][2]string{{"无显示", "None"}, {"蓝条", "Strip"}})
			y = a.islandToggles(p, x, y, w, []islandToggleRow{
				{"鼠标触碰边缘显示", "右键隐藏后可触碰屏边或用托盘找回。", "EdgeHoverRevealEnabled", false},
				{"自由悬浮", "允许拖动胶囊到任意位置或屏幕并自动保存。", "Floating", false},
				{"点击封面或歌名打开播放器", "只影响音乐卡片的封面和标题。", "MusicClickOpenApp", false},
			})
		}
		return y
	}
	s := &p.Scheme
	if !a.Shell60 || a.Page != PageIsland60 {
		settingCard(x, y, w, 104, s.PrimaryContainer)
		Label("认识你的灵动岛", x+24, y+19, 18, s.OnPrimaryContainer, true, w-230)
		Label("在实际灵动岛上练习展开、切换、隐藏与找回", x+24, y+54, 12, s.OnPrimaryContainer, false, w-230)
		Button(p, "练习手势", x+w-174, y+29, 150, 46, "练习手势", "play_arrow", false, true, a.startGestureTutorial)
		y += 128
	}
	y = a.islandHeading(p, "出现与退场", x, y, w)
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{"暂停音乐后隐藏", "有计时器等活动或开启常驻时继续显示。", "HideWhenPaused", true},
		{"始终置顶", "不抢占键盘焦点。", "AlwaysOnTop", true},
	})
	y = a.islandHeading(p, "手势与位置", x, y, w)
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{"悬停展开", "鼠标经过胶囊时展开当前活动。", "HoverExpand", false},
		{"点击任意区域展开", "点击胶囊主体展开当前活动。", "ClickAnywhereExpand", true},
		{"鼠标滚轮切换活动", "在灵动岛胶囊或卡片上滚动鼠标滚轮，切换音乐、计时与待办；与沿屏边拖拽吸附零冲突。", "SwipeActivities", true},
	})
	y = a.islandHeading(p, "隐藏行为", x, y, w)
	y = a.islandChoices(p, x, y, w, "隐藏后显示", "HiddenDisplay", "Strip",
		[][2]string{{"无显示", "None"}, {"蓝条", "Strip"}})
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{"鼠标触碰边缘显示", "右键可隐藏灵动岛；设为无显示时可触碰边缘或用托盘找回。", "EdgeHoverRevealEnabled", false},
		{"自由悬浮", "允许直接按住胶囊或卡片拖动到任意位置或屏幕，并自动保存。", "Floating", false},
		{"点击封面或歌名打开播放器", "只影响音乐卡片的封面和标题。", "MusicClickOpenApp", false},
	})
	y = a.islandHeading(p, "系统状态提示", x, y, w)
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{"系统状态提示", "大小写锁定、数字锁定、麦克风静音与触控板状态。", "SystemStateHintsEnabled", true},
	})
	y = a.islandChoices(p, x, y, w, "提示位置", "SystemStateHintPlacement", "Island",
		[][2]string{{"灵动岛内", "Island"}, {"屏幕下方", "Bottom"}})
	if a.Shell60 && a.Page == PageIsland60 {
		return y
	}
	Button(p, "切换显示", x, y, 152, 44, "显示 / 隐藏", "dialpad", true, true, func() {
		a.command("toggleVisibility", nil)
	})
	Button(p, "预览通知", x+168, y, 152, 44, "预览通知", "", true, true, func() {
		a.command("notificationPreview", nil)
	})
	return y + 64
}

// islandResidentBody60 统一渲染现代化的「常驻模式」配置界面，彻底消除原“灵动岛常驻 / 空闲轮播 / 屏幕小条”三头割裂。
func (a *App) islandResidentBody60(p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	y = a.islandPersistent60(&t, x, y, w) + themes.CardGap60
	// 任务栏嵌入 / 侧边吸附的细粒度进阶参数收拢到按需展开抽屉，常规使用一屏极简清爽
	card60(&t, x, y, w, themes.RowHeight56, themes.RadiusCard60)
	y = generalAction60(&t, x, y, w, "侧边与任务栏进阶选项", "封面进度样式、无歌词回退策略与任务栏图标避让。", boolText(a.persistentDetailsOpen60, "收起选项", "展开选项"), ButtonKindSecondary, true, func() {
		a.persistentDetailsOpen60 = !a.persistentDetailsOpen60
		a.requestRebuild()
	}) + themes.CardGap60
	if a.persistentDetailsOpen60 {
		y = a.dockAndIdleCards(p, x, y, w)
	}
	return y
}

// islandTabMotion is tab 131: 光效、动效与圆角.
func (a *App) islandTabMotion(p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	y = a.islandHeading(p, "歌词切换", x, y, w)
	lineH := chipGridH60(w-32, len(lineModes60))
	card60(&t, x, y, w, lineH+110, 0)
	a.linePicker60(&t, x+16, y+16, w-32)
	layerY := y + 16 + lineH + 14
	label60("叠加特效", x+16, layerY+7, 13, t.secondary, 400, 64)
	a.lyricLayers60(&t, x+86, layerY, w-102)
	detail := "可多选。四种粒子都从当前字蹦出；逐行歌词只保留 Emoji 换句。"
	if !a.Connected {
		detail = "离线选择仅用于首页预演，不会更改桌面岛。"
	}
	label60(detail, x+16, layerY+40, 12, t.muted, 400, w-32)
	y += lineH + 128
	y = a.islandHeading(p, "逐字动效", x, y, w)
	wordH := chipGridH60(w-32, len(wordModes60))
	card60(&t, x, y, w, wordH+62, 0)
	a.wordPicker60(&t, x+16, y+14, w-32)
	label60("需要逐字时间轴；打字、蹦字、擦显、淡入会逐字显示。", x+18, y+wordH+28, 12, t.secondary, 400, w-36)
	y += wordH + 82
	return a.islandMotionCurve60(p, x, a.islandGlow60(p, x, y, w), w)
}

// islandGlow60 is the light around the island's edge.
func (a *App) islandGlow60(p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	y = a.islandHeading(p, "边缘柔光", x, y, w)
	rows := []struct{ title, hint, key string }{
		{"音乐光晕", "沿岛边缘轻轻呼吸，暂停后淡出", "MusicGlowEnabled"},
		{"计时运行光晕", "计时过程中显示，暂停时渐隐", "TimerGlowEnabled"},
		{"更新微光", "下载和校验时显示一圈雾蓝色微光", "UpdateGlowEnabled"},
	}
	if a.Shell60 && a.Page == PageIsland60 {
		rows = rows[1:] // The stage above already switches the music glow.
	}
	modeY := y + float32(len(rows))*64
	card60(&t, x, y, w, modeY-y+60, 0)
	for i, row := range rows {
		row := row
		yy := y + float32(i)*64
		on := a.leafBool(row.key, false)
		label60(row.title, x+18, yy+10, 14, t.text, 500, w-96)
		label60(row.hint, x+18, yy+34, 12, t.secondary, 400, w-96)
		toggle60(&t, x+w-60, yy+20, on, func() { a.pushNative(row.key, !on) }).Key(row.key).Label(row.title).AccessSelected(on)
		rule60(&t, x+18, yy+63, w-36)
	}
	label60("音乐光晕方式", x+18, modeY+20, 14, t.text, 500, w-224)
	segmented60(&t, []string{"柔和呼吸", "音乐律动"}, x+w-200, modeY+13, 182, 34, boolInt(a.islandString("MusicGlowMode", "Breath") == "Rhythm"), func(i int) {
		a.pushNative("MusicGlowMode", []string{"Breath", "Rhythm"}[i])
	})
	return modeY + 60 + themes.CardGap60
}

func (a *App) islandMotionCurve60(p *Palette, x, y, w float32) float32 {
	y = a.islandHeading(p, "动效曲线与弹簧", x, y, w)
	y = a.motionCurveEditor(p, x, y, w)
	// def/min/max mirror island_settings.rs motion rows; the ranges must stay
	// inside config.rs validate_setting or the island silently rejects the commit
	// and the knob snaps back (MotionDuration 250–1200, Collapse 150–700, Gap 0–24,
	// Spring* 100–1000/10–80/0.3–2, CapsuleCornerRadius 8–48; 0 used to square
	// the collapsed capsule and is now rejected natively, so the knob must not
	// offer it).
	motionDur := prefs.CanonicalMotionBounds["Duration"]
	motionCollapse := prefs.CanonicalMotionBounds["CollapseDuration"]
	motionGap := prefs.CanonicalMotionBounds["Gap"]
	springMass := prefs.CanonicalSpringBounds["Mass"]
	springStiff := prefs.CanonicalSpringBounds["Stiffness"]
	springDamp := prefs.CanonicalSpringBounds["Damping"]
	capRadius := prefs.CanonicalNumericBounds["CapsuleCornerRadius"]
	y = a.islandRanges(p, x, y, w,
		islandRangeSpec{"动效时长", "MotionDuration", motionDur.Fallback, motionDur.Min, motionDur.Max, "ms"},
		islandRangeSpec{"收起时长", "MotionCollapseDuration", motionCollapse.Fallback, motionCollapse.Min, motionCollapse.Max, "ms"},
		islandRangeSpec{"卡片间距", "MotionGap", motionGap.Fallback, motionGap.Min, motionGap.Max, "px"},
		islandRangeSpec{"弹簧质量", "SpringMass", springMass.Fallback, springMass.Min, springMass.Max, ""},
		islandRangeSpec{"弹簧刚度", "SpringStiffness", springStiff.Fallback, springStiff.Min, springStiff.Max, ""},
		islandRangeSpec{"弹簧阻尼", "SpringDamping", springDamp.Fallback, springDamp.Min, springDamp.Max, ""},
		islandRangeSpec{"胶囊圆角", "CapsuleCornerRadius", capRadius.Fallback, capRadius.Min, capRadius.Max, "px"},
	)
	return y
}

var playerGroups = [][2]any{
	{"国内平台", [][2]string{{"网易云音乐", "Netease"}, {"QQ 音乐", "QQMusic"}, {"酷狗", "Kugou"}, {"酷我", "Kuwo"}, {"汽水音乐", "SodaMusic"}}},
	{"国外平台", [][2]string{{"Spotify", "Spotify"}, {"Apple Music", "AppleMusic"}, {"YouTube Music", "YouTubeMusic"}}},
	{"本地播放器", [][2]string{{"PotPlayer", "PotPlayer"}, {"Foobar2000", "Foobar2000"}, {"MusicBee", "MusicBee"}, {"AIMP", "AIMP"}, {"Salt Player", "SaltPlayer"}}},
	{"其他来源", [][2]string{{"洛雪音乐", "LXMusic"}, {"MusicFree", "MusicFree"}, {"Cider", "Cider"}, {"YesPlayMusic", "YesPlayMusic"}}},
}

// islandTabPlayers is tab 132: 播放器与同步.
func (a *App) islandTabPlayers(p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	mode := a.islandString("PlayerResponseMode", "All")
	if a.Shell60 {
		const pad, rowH = themes.CardPad60, themes.RowHeight56
		inner := w - 2*pad
		rows := 2
		if mode == "Selected" {
			rows = 3
		}
		cardH := float32(rows) * rowH
		card60(&t, x, y, w, cardH, themes.RadiusCard60)
		cur := y
		// 1. 响应范围
		label60("响应范围", x+pad, cur+8, 14, t.text, 500, inner-230)
		label60("控制响应哪些音乐播放器，浏览器媒体可独立开关", x+pad, cur+30, 12, t.secondary, 400, inner-230)
		segmented60(&t, []string{"所有播放器", "指定播放器"}, x+w-pad-216, cur+11, 216, 34, boolInt(mode == "Selected"), func(i int) {
			a.pushNative("PlayerResponseMode", []string{"All", "Selected"}[i])
		})
		cur += rowH
		rule60(&t, x+pad, cur, inner)

		// 2. 仅「指定播放器」时展示紧凑多选下拉（告别 17 枚芯片墙）
		if mode == "Selected" {
			selectedLower := strings.ToLower(a.islandString("SelectedSources", ""))
			var picked []string
			for _, group := range playerGroups {
				players, _ := group[1].([][2]string)
				for _, player := range players {
					if strings.Contains(selectedLower, strings.ToLower(player[1])) {
						picked = append(picked, player[0])
					}
				}
			}
			summary := "点击勾选播放器"
			if len(picked) > 0 {
				summary = fmt.Sprintf("已选 %d 个 · %s", len(picked), strings.Join(picked[:min(2, len(picked))], "、"))
				if len(picked) > 2 {
					summary += "…"
				}
			}
			const pickerW float32 = 216
			label60("指定播放器", x+pad, cur+8, 14, t.text, 500, inner-pickerW-16)
			label60("涵盖国内平台、海外平台与本地播放器共 17 款", x+pad, cur+30, 12, t.secondary, 400, inner-pickerW-16)
			a.popoverMenu60("players-selected-picker", summary, "选择指定播放器", func(menu *ui.Menu) {
				for gi, group := range playerGroups {
					if gi > 0 {
						menu.Separator()
					}
					players, _ := group[1].([][2]string)
					for _, player := range players {
						pid := player[1]
						on := strings.Contains(selectedLower, strings.ToLower(pid))
						menu.Item(player[0]).Checked(on).OnClick(func() {
							a.togglePlayer(pid)
						})
					}
				}
			}).Style(
				mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x+w-pad-pickerW), mygostyle.Top(cur+13),
				mygostyle.Width(pickerW), mygostyle.Height(30),
			)
			cur += rowH
			rule60(&t, x+pad, cur, inner)
		}

		// 3. 浏览器媒体
		browserOn := a.islandBool("BrowserMediaEnabled", false)
		SettingRow60(&t, x+pad, cur, inner, "浏览器媒体", "在浏览器中播放音视频时也唤出灵动岛。", false, func(rx, ry, rh float32) {
			toggle60(&t, rx-36, ry+(rh-24)/2, browserOn, func() { a.pushNative("BrowserMediaEnabled", !browserOn) }).Label("BrowserMediaEnabled")
		})
		y += cardH + themes.CardGap60
		offsetBound := prefs.CanonicalNumericBounds["OffsetMilliseconds"]
		return a.islandRange(p, x, y, w, "歌词同步偏移", "OffsetMilliseconds", offsetBound.Fallback, offsetBound.Min, offsetBound.Max, "ms")
	}
	y = a.islandHeading(p, "响应哪些播放器", x, y, w)
	card60(&t, x, y, w, 132, 0)
	label60("响应范围", x+18, y+14, 14, t.text, 500, w-36)
	label60("浏览器媒体单独控制", x+18, y+35, 12, t.secondary, 400, w-36)
	segmented60(&t, []string{"所有播放器", "指定播放器"}, x+w-234, y+16, 216, 34, boolInt(mode == "Selected"), func(i int) {
		a.pushNative("PlayerResponseMode", []string{"All", "Selected"}[i])
	})
	rule60(&t, x+18, y+66, w-36)
	label60("网易云进度拖动", x+18, y+80, 14, t.text, 500, w-36)
	label60("启动后自动连接，最小化或收进托盘后也能拖动进度。", x+18, y+101, 12, t.secondary, 400, w-36)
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
		{"浏览器媒体", "在浏览器中播放的音频也唤出灵动岛。", "BrowserMediaEnabled", false},
	})
	y = a.islandHeading(p, "歌词同步", x, y, w)
	offsetBound := prefs.CanonicalNumericBounds["OffsetMilliseconds"]
	y = a.islandRange(p, x, y, w, "同步偏移", "OffsetMilliseconds", offsetBound.Fallback, offsetBound.Min, offsetBound.Max, "ms")
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{"在线补全歌曲信息", "信息缺失时补全封面、歌名与歌词。", "OnlineSongInfo", true},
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
	{"胶囊", "Pill"}, {"圆形", "Circle"}, {"方形", "Square"}, {"菱形", "Diamond"},
	{"心形", "Heart"}, {"花朵", "Flower"}, {"贝壳", "Clam"}, {"云朵", "Puffy"},
}

var musicBarStyles = [][2]string{
	{"标准", "Normal"}, {"波浪", "Wavy"}, {"圆角", "Rounded"}, {"纤细", "Thin"},
	{"厚重", "Thick"}, {"渐变", "Gradient"}, {"分段", "Segmented"}, {"圆点", "Dots"},
}

func (a *App) islandTabProgress(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	y = a.islandToggles(p, x, y, w, []islandToggleRow{{"进度条柔光", "只在已播放的进度周围显示柔光。", "ProgressBarGlow", true}})
	y = a.islandHeading(p, "进度条样式", x, y, w)
	y = a.styleChipGrid(p, x, y, w, musicBarStyles, "ProgressBarStyle", "Normal")
	thumbOn := a.islandBool("ProgressBarThumbEnabled", false)
	y = a.islandToggles(p, x, y, w, []islandToggleRow{
		{"显示滑块", "进度末端显示当前主题的滑块。", "ProgressBarThumbEnabled", false},
		{"滑块自转", "滑块随播放缓慢旋转。", "ProgressBarThumbSpin", false},
	})
	if thumbOn {
		y = a.islandHeading(p, "滑块样式", x, y, w)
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
	y = a.islandHeading(p, "播放按钮主题", x, y, w)
	return transportCards(p, x+24, y, w-48, a.islandString("TransportTheme", "Layered"), func(value string) {
		a.pushNative("TransportTheme", value)
	})
}

func transportCards(p *Palette, x, y, w float32, selected string, choose func(string)) float32 {
	s := &p.Scheme
	themes := [][2]string{
		{"礁石", "Reef"}, {"细砂", "Sand"}, {"晨雾", "Mist"},
		{"墨屿", "InkIsle"}, {"双潮", "Tide"}, {"留白", "Whitespace"},
		{"光环", "Halo"}, {"叠影", "Layered"},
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
		card := ui.ButtonBase().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(cardX), mygostyle.Top(cardY), mygostyle.Width(cw), mygostyle.Height(92), mygostyle.Radius(16)).Label("选择" + theme[0] + "主题")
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
