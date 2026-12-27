package ui

import (
	"fmt"
	"math"
	"strings"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// island20Page 100% 全幅双栏灵动岛工作室：
// 左区（46%）：沉浸深空灵动岛实时舞台 + 状态指南 + 物理液态玻璃光学引擎遥测卡（绝不与右侧重复渲染快速配置）；
// 右区（54%，1px 左分割线固定属性检查器）：基础 / 模块 / 高级 / 快速配置 Tab 与舒展的参数和拖拽编排区。
func (a *App) island20Page(x, y, w float32) float32 {
	a.ensureIslandDraft60()
	t := theme60(&a.Palette)
	if w < 940 {
		cursor := a.islandGuide20(&t, x+16, y+12, w-32) + themes.SpaceSM60
		const stageH float32 = 200
		a.islandPreviewCard60(&t, x+16, cursor, w-32, stageH)
		return a.islandGroups60(&t, x+16, cursor+stageH+themes.CardGap60, w-32)
	}

	leftW := min(float32(520), max(float32(430), w*0.44))
	rightX := x + leftW
	rightW := w - leftW

	// 左区：状态条 + 272px 深空大尺寸实时预览舞台 + 物理液态玻璃引擎参数摘要
	lx := x + 20
	lw := leftW - 40
	ly := a.islandGuide20(&t, lx, y+14, lw) + 12
	const stageH float32 = 272
	a.islandPreviewCard60(&t, lx, ly, lw, stageH)
	ly += stageH + 16

	// 左区下方：灵动岛深空磨砂凝光玻璃引擎摘要卡（与右侧设置分工明确、零冗余重复）
	const infoH float32 = 176
	card60(&t, lx, ly, lw, infoH, themes.RadiusCard60)
	heading60("灵动岛深空磨砂玻璃引擎", lx+16, ly+14, 14, t.text, lw-120)
	Badge60(&t, themes.ToneSuccess, "WUC 实时磨砂", lx+lw-104, ly+13)
	rule60(&t, lx+16, ly+44, lw-32)
	specs := [3][2]string{
		{"光学合成方案", "WUC 矢量圆角实时模糊 · 零畸变纯净磨砂"},
		{"光泽与轮廓", "125° 对角天光微光泽 · 全周 1px 锋利发丝边"},
		{"音乐展开卡", "560×192 双栏对称布局 · 三行双语歌词舞台"},
	}
	for i, sp := range specs {
		ry := ly + 54 + float32(i)*36
		if i > 0 {
			rule60(&t, lx+16, ry-4, lw-32)
		}
		label60(sp[0], lx+16, ry+4, 12, t.muted, 500, 96)
		rightLabel60(sp[1], lx+112, ry+4, lw-128, 12, t.secondary, false)
	}
	ly += infoH + 20

	// 右区：1px 全高分割线 + 宽敞的属性检查器（基础 / 模块 / 高级 / 快速配置）
	ry := a.islandGroups60(&t, rightX+20, y+14, rightW-40) + 20

	totalH := max(ly, ry)
	ui.Box().Style(style.Position(style.Absolute), style.Left(rightX), style.Top(y), style.Width(1), style.Height(max(float32(clipH), totalH-y)), style.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
	return totalH
}

func (a *App) islandPresets20(t *tokens60, x, y, w float32) float32 {
	y = SectionHeader60(t, "快速配置", "点击后立即生效。三套配置都会开启全屏自动隐藏。", x, y, w)
	presets := [...]struct {
		key, title, badge, desc string
	}{
		{"music", "纯净听歌党", "推荐", "标准岛，关闭双胶囊"},
		{"productivity", "桌面效率党", "办公", "标准岛，开启双胶囊、验证码和设备提醒"},
		{"gaming", "游戏防误触", "沉浸", "迷你胶囊，关闭双胶囊"},
	}
	const gap = themes.CardGap60
	const cardH float32 = 76
	// Only use columns if the longest effect description fits in full.
	cw := (w - gap*2) / 3
	stacked := cw < textWidth60(presets[1].desc, themes.TypeCaption60.Size)+themes.CardPad60*2
	if stacked {
		cw = w
	}
	for i, p := range presets {
		px := x + float32(i)*(cw+gap)
		if stacked {
			px = x
			if i > 0 {
				y += cardH + gap
			}
		}
		a.renderPresetCard20(t, px, y, cw, cardH, p.key, p.title, p.badge, p.desc)
	}
	return y + cardH
}

func (a *App) renderPresetCard20(t *tokens60, x, y, w, h float32, key, title, badge, desc string) {
	active := a.activePreset20 == key
	btn := ui.ButtonBase().Key("island-preset-"+key).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(themes.RadiusCard60), style.Cursor(style.CursorPointer)).Label("场景预设 " + title)
	// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
	btn.Style(style.Background(Col(t.surface)))
	if active {
		btn.Style(style.BorderWidth(1.5), style.BorderColor(Col(t.blue)))
	} else if t.highContrast {
		btn.Style(style.BorderWidth(1), style.BorderColor(Col(t.border)), style.Hover(style.Of(style.BorderWidth(1), style.BorderColor(Col(t.blue)))))
	} else {
		btn.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)), style.Hover(style.Of(style.BorderWidth(1), style.BorderColor(Col(t.blue)))))
	}
	btn.OnClick(wrapClick(func() {
		a.applyScenePreset20(key)
	}))
	btn.Children(func() {
		heading60(title, themes.CardPad60, 13, themes.TypeSectionTitle60.Size, t.text, w-94).IgnoreInput(true)
		tag := badge
		tagCol := t.secondary
		if active {
			tag = "使用中"
			tagCol = t.blue
		}
		chip60(t, tag, w-themes.CardPad60-52, 12, 52, 22, tagCol, active)
		label60(desc, themes.CardPad60, 42, themes.TypeCaption60.Size, t.secondary, 400, w-themes.CardPad60*2).Style(style.Overflow(style.Clip)).IgnoreInput(true)
	})
}

func (a *App) applyScenePreset20(key string) {
	a.activePreset20 = key
	d := a.islandDraft
	switch key {
	case "music":
		d.sizeMode = "classic"
		d.dualSatellite = false
		d.hideFullscreen = true
		d.dirty = true
		a.islandDraft = d
		a.applyIsland60()
		a.pushToast("已切换「纯净听歌党」预设（即时生效）")
	case "productivity":
		d.sizeMode = "classic"
		d.dualSatellite = true
		d.hideFullscreen = true
		if d.modules != nil {
			d.modules["devices"] = true
			d.modules["verification"] = true
		}
		d.dirty = true
		a.islandDraft = d
		a.applyIsland60()
		a.pushToast("已切换「桌面效率党」预设（即时生效）")
	case "gaming":
		d.sizeMode = "mini"
		d.dualSatellite = false
		d.hideFullscreen = true
		d.dirty = true
		a.islandDraft = d
		a.applyIsland60()
		a.pushToast("已切换「游戏防误触」预设（即时生效）")
	}
}

func (a *App) islandGuide20(t *tokens60, x, y, w float32) float32 {
	status, hint, tone := "等待连接", "请启动点屿主程序以查看预览。", themes.ToneNeutral
	if a.Connected {
		status, hint, tone = "已连接", "更改设置后立即生效。", themes.ToneSuccess
	}
	badgeW := Badge60(t, tone, status, x, y+4)
	// Shell60 already places the tutorial in its title bar.
	right := x + w - themes.SpaceMD60
	if !a.Shell60 {
		Button60(t, "30 秒教程", right-110, y, 110, 30, "30 秒教程", "play_arrow", ButtonKindSecondary, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
		right -= 116
	}
	label60(hint, x+badgeW+12, y+6, themes.TypeCaption60.Size, t.secondary, 400, right-x-badgeW-112)
	guide := "展开指南"
	if a.guideCollapsed60 {
		guide = "收起"
	}
	Button60(t, guide, right-88, y, 88, 30, guide, "", ButtonKindText, true, func() {
		a.guideCollapsed60 = !a.guideCollapsed60
	})
	y += 30
	if !a.guideCollapsed60 {
		return y
	}
	y += themes.SpaceSM60
	steps := [...][2]string{
		{"展开卡片", "点击或悬停在胶囊上，切歌、拖动进度条或调节音量。"},
		{"切换活动", "在胶囊上滚动滚轮，切换音乐、番茄钟和常驻内容。"},
		{"移动与隐藏", "拖到屏幕两侧切换为歌词岛。右键隐藏，从托盘恢复。"},
	}
	card60(t, x, y, w, float32(len(steps))*themes.RowHeight44, themes.RadiusCard60)
	for i, step := range steps {
		if i > 0 {
			rule60(t, x+themes.CardPad60, y, w-2*themes.CardPad60)
		}
		label60(step[0], x+themes.CardPad60, y+13, themes.TypeBodyStrong60.Size, t.text, 500, 92)
		label60(step[1], x+118, y+14, themes.TypeCaption60.Size, t.secondary, 400, w-118-themes.CardPad60)
		y += themes.RowHeight44
	}
	return y
}

// islandMedia20 以 COUI 17 现代水平宽幅卡片重做媒体播放与歌词控制（原概览音乐卡的 2.0 升级版）。
func (a *App) islandMedia20(t *tokens60, x, y, w float32) float32 {
	const h float32 = 148
	card60(t, x, y, w, h, themes.RadiusCard60)

	// 左侧 96×96 圆角专辑封面
	const cover float32 = 96
	cx, cy := x+22, y+(h-cover)/2
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if bmp := a.coverBitmap(); bmp != nil {
		// TODO(mygo 1.0): .Top(cy) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Image(bmp).Fit(ui.Cover).Style(style.Position(style.Absolute), style.Left(cx), style.Top(cy), style.Width(cover), style.Height(cover), style.Radius(18))
	} else {
		// TODO(mygo 1.0): .Top(cy) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(cx), style.Top(cy), style.Width(cover), style.Height(cover), style.Radius(18), style.Background(Col(t.inset))).Children(func() {
			icon60("music_note", cover/2-15, cover/2-15, 30, t.muted)
		})
	}

	hasTrack := a.hasTrack()
	playing := hasTrack && a.playing()
	status, pillText := a.musicStatus60()
	title := strings.TrimSpace(stateString(a.State, "", "title"))
	artist := strings.TrimSpace(stateString(a.State, "", "artist"))
	lyric := strings.TrimSpace(stateString(a.State, "", "lyric"))
	if title == "" {
		title = "当前没有播放歌曲"
	}
	sub := artist
	if lyric != "" {
		if sub != "" {
			sub += "  ·  " + lyric
		} else {
			sub = lyric
		}
	}
	if sub == "" {
		sub = "打开网易云、QQ 音乐或网页播放器后将自动同步到灵动岛"
	}

	// 中间歌曲信息 + COUI 17 进度条
	midX := cx + cover + 20
	ctrlAreaW := float32(180)
	midW := max(180, w-22-cover-20-ctrlAreaW-24)

	dot := t.muted
	if playing {
		dot = t.green
	}
	// TODO(mygo 1.0): .Left(midX) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(Col(dot)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(midX), style.Top(y+24), style.Width(7), style.Height(7), style.Radius(3.5), style.Background(Col(dot))).IgnoreInput(true)
	label60(status+" · "+pillText, midX+13, y+19, 12, t.secondary, 500, midW-16).Style(style.Overflow(style.Clip))
	heading60(title, midX, y+42, 18, t.text, midW).Style(style.Overflow(style.Clip))
	label60(sub, midX, y+68, 13, t.secondary, 400, midW).Style(style.Overflow(style.Clip))

	// 进度条与时间（保留「概览播放进度」无障碍标签以兼容自动化测试）
	dur, _ := stateFloat(a.State, "duration")
	pos, _ := stateFloat(a.State, "position")
	frac := 0.0
	if dur > 0 {
		frac = clamp01(pos / dur)
	}
	canSeek := hasTrack && a.Connected && a.State["canSeek"] == true && dur > 0
	a.overviewSeekbar60(t, midX, y+98, midW, 18, frac, canSeek, func(f float64) {
		a.command("media", map[string]any{"action": "seek", "seconds": f * dur})
	})
	label60(clock60(pos), midX, y+118, 12, t.muted, 400, 64)
	rightLabel60(clock60(dur), midX+midW-64, y+118, 64, 12, t.muted, false)

	// 右侧 COUI 17 圆形媒体控制钮（上一首 / 蓝色大圆播放暂停 / 下一首）
	ctrlX := x + w - 22 - 156
	ctrlY := y + (h-48)/2
	playLabel := "继续播放"
	if playing {
		playLabel = "暂停播放"
	}
	controls := [3]struct {
		label, action string
		idx           int
		primary       bool
		size          float32
	}{
		{"上一首", "previous", 0, false, 40},
		{playLabel, "toggle", 1, true, 52},
		{"下一首", "next", 2, false, 40},
	}
	cxBtn := ctrlX
	for _, ctrl := range controls {
		ctrl := ctrl
		by := ctrlY + (48-ctrl.size)/2
		// TODO(mygo 1.0): .Left(cxBtn) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(by) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(ctrl.size) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Height(ctrl.size) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Radius(ctrl.size / 2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Radius(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		btn := ui.ButtonBase().Key("media20-"+ctrl.action).Style(style.Position(style.Absolute), style.Left(cxBtn), style.Top(by), style.Width(ctrl.size), style.Height(ctrl.size), style.Radius(ctrl.size/2), style.Cursor(style.CursorPointer)).Label(ctrl.label)
		ink := t.text
		if ctrl.primary {
			if hasTrack {
				// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
				btn.Style(style.Background(Col(t.blue)))
				ink = t.onBlue
			} else {
				// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
				btn.Style(style.Background(Col(t.inset)))
				ink = t.muted
			}
		} else {
			if !hasTrack {
				btn.Style(style.Background(Col(t.inset)))
				ink = t.muted
			} else {
				btn.Style(style.Background(Col(t.inset)), style.Hover(style.Background(Col(t.control))))
			}
		}
		if !hasTrack {
			btn.Disabled(true).DimDisabled(false)
		} else {
			action := ctrl.action
			btn.OnClick(func() {
				a.command("media", map[string]any{"action": action})
			})
		}
		btn.Children(func() {
			drawMusicControl60(ctrl.idx, ink, playing)
		})
		cxBtn += ctrl.size + 12
	}
	return y + h
}

// islandStatusGroup20 以 COUI 17 CardListGroup 偏好行重做系统实时状态（天气城市可点、电池/CPU/内存、快捷设置直达）。
func (a *App) islandStatusGroup20(t *tokens60, x, y, w float32) float32 {
	const rowH float32 = 62
	const rows = 3
	cardH := rowH * rows
	card60(t, x, y, w, cardH, themes.RadiusCard60)

	// 行 1：所在城市与天气（点击直接打开城市设置弹窗，保留「设置天气城市」无障碍标签）
	weather, _ := a.State["weather"].(map[string]any)
	city := strings.TrimSpace(a.configuredWeatherCity())
	weatherVal := weatherLabel60(weather)
	if city == "" && weatherVal == "" {
		weatherVal = "未设置城市 · 点击配置"
	} else if weatherVal == "" {
		weatherVal = city
	}
	r0 := ui.ButtonBase().Key("status20-weather").Style(
		style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(rowH),
		style.Radius(themes.RadiusCard60),
		style.Hover(style.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))),
		style.Cursor(style.CursorPointer),
	).Label("设置天气城市")
	// TODO(mygo 1.0): this handler changes a.cityPrompt, which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
	r0.OnClick(func() {
		a.cityPrompt = &cityPromptState{text: a.configuredWeatherCity()}
		a.Refresh()
	})
	r0.Children(func() {
		// TODO(mygo 1.0): .Background(AlphaCol(t.orange, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(20), style.Top(13), style.Width(36), style.Height(36), style.Radius(12), style.Background(AlphaCol(t.orange, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
			icon60("light_mode", 9, 9, 18, t.orange)
		})
		label60("天气与所在城市", 68, 12, 15, t.text, 500, 200).IgnoreInput(true)
		label60("用于在灵动岛常驻条与桌面组件中显示实时温度", 68, 35, 12, t.secondary, 400, w-300).Style(style.Overflow(style.Clip)).IgnoreInput(true)
		rightLabel60(weatherVal+"  ›", w-240, 21, 220, 13, t.secondary, false).IgnoreInput(true)
	})

	// 行 2：实时硬件负载（CPU / 内存 / 电量）
	y1 := y + rowH
	rule60(t, x+68, y1, w-88)
	metrics, _ := a.State["systemMetrics"].(map[string]any)
	cpu, _ := stateFloat(metrics, "cpuPercent")
	mem, _ := stateFloat(metrics, "memoryPercent")
	bat, _ := a.State["battery"].(map[string]any)
	batPct, hasBat := stateFloat(bat, "percent")
	sysVal := fmt.Sprintf("CPU %.0f%% · 内存 %.0f%%", cpu, mem)
	if hasBat && batPct >= 0 {
		sysVal += fmt.Sprintf(" · 电量 %.0f%%", batPct)
	}
	// TODO(mygo 1.0): .Background(AlphaCol(t.green, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+20), style.Top(y1+13), style.Width(36), style.Height(36), style.Radius(12), style.Background(AlphaCol(t.green, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
		icon60("bolt", 9, 9, 18, t.green)
	})
	label60("系统实时负载与电量", x+68, y1+12, 15, t.text, 500, 220)
	label60("同步自原生内核，可按需在上方开启常驻监控显示", x+68, y1+35, 12, t.secondary, 400, w-320).Style(style.Overflow(style.Clip))
	rightLabel60(sysVal, x+w-260, y1+21, 240, 13, t.secondary, false)

	// 行 3：高频设置快捷直达（解决 Issue #30 找不到各项设置藏在哪的问题）
	y2 := y + rowH*2
	rule60(t, x+68, y2, w-88)
	// TODO(mygo 1.0): .Background(AlphaCol(t.blue, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+20), style.Top(y2+13), style.Width(36), style.Height(36), style.Radius(12), style.Background(AlphaCol(t.blue, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
		icon60("settings", 9, 9, 18, t.blue)
	})
	label60("常用进阶设置直达", x+68, y2+12, 15, t.text, 500, 180)
	label60("直达歌词来源、通知筛选与灵动岛材质动效", x+68, y2+35, 12, t.secondary, 400, w-400).Style(style.Overflow(style.Clip))
	Button60(t, "音乐歌词设置", x+w-316, y2+14, 92, 34, "音乐歌词", "", 1, true, func() {
		a.openSettings(132)
	})
	Button60(t, "通知提醒设置", x+w-216, y2+14, 92, 34, "通知提醒", "", 1, true, func() {
		a.openSettings(2)
	})
	Button60(t, "材质与动效", x+w-116, y2+14, 96, 34, "材质动效", "", 1, true, func() {
		a.openSettings(129)
	})

	return y + cardH
}

func (a *App) islandAppearanceGroup20(t *tokens60, x, y, w float32) float32 {
	const pad = themes.CardPad60
	const row = themes.RowHeight44
	const inset = themes.SpaceXS60
	const h = 4*row + 2*themes.RowHeight56 + 2*inset
	card60(t, x, y, w, h, themes.RadiusCard60)
	left, right := x+pad, x+w-pad
	inner := right - left
	cur := y + inset
	d := &a.islandDraft
	mode := 0
	if d.sizeMode == "mini" {
		mode = 1
	}
	// The segmented picker and display menu exceed SettingRow60's trailing slot.
	wideRow := func(title string, control func(float32)) {
		label60(title, left, cur+(row-themes.TypeBodyStrong60.LineHeight)/2, themes.TypeBodyStrong60.Size, t.text, 500, inner-236)
		control(cur + (row-30)/2)
		cur += row
		rule60(t, left, cur, inner)
	}
	wideRow("灵动岛形态", func(top float32) {
		segmented60(t, []string{"标准悬浮岛", "迷你胶囊"}, right-216, top, 216, 30, mode, func(i int) {
			next := a.islandDraft
			if i == 1 {
				next.sizeMode = "mini"
			} else {
				next.sizeMode = "classic"
			}
			next.dirty = true
			a.islandDraft = next
			a.applyIsland60()
		})
	})
	rangeRow := func(title, key string, value, lo, hi float64, commit func(float64)) {
		const numberW float32 = 66
		trackW := min(float32(360), inner-144-numberW)
		label60(title, left, cur+(row-themes.TypeBodyStrong60.LineHeight)/2, themes.TypeBodyStrong60.Size, t.text, 500, inner-trackW-numberW-12)
		slider60(t, key, right-numberW-trackW, cur+(row-24)/2, trackW, 24, value, lo, hi, commit)
		rightLabel60(fmt.Sprintf("%.0f px", value), right-numberW, cur+13, numberW, themes.TypeBodyStrong60.Size, t.blue, true)
		cur += row
		rule60(t, left, cur, inner)
	}
	rangeRow("顶部悬空距", "island-top-gap", d.topGap, 0, 32, func(value float64) {
		next := a.islandDraft
		next.topGap = math.Round(value)
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60()
	})
	cur = SettingRow60(t, left, cur, inner, "全屏应用自动隐藏", "退出全屏后自动恢复显示。", true, func(rx, ry, rh float32) {
		toggle60(t, rx-40, ry+(rh-24)/2, d.hideFullscreen, func() {
			next := a.islandDraft
			next.hideFullscreen = !next.hideFullscreen
			next.dirty = true
			a.islandDraft = next
			a.applyIsland60()
		}).Label("全屏应用自动隐藏")
	})
	wideRow("显示所在屏幕", func(top float32) { a.islandDisplayPicker(right-216, top, 216, 30) })
	rangeRow("展开卡片圆角", "island-corner", d.cornerRadius, 8, 48, func(value float64) {
		next := a.islandDraft
		next.cornerRadius = math.Round(value)
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60()
	})
	SettingRow60(t, left, cur, inner, "多任务双胶囊显示", "听歌时，将运行中的番茄钟单独显示。", false, func(rx, ry, rh float32) {
		toggle60(t, rx-40, ry+(rh-24)/2, d.dualSatellite, func() {
			next := a.islandDraft
			next.dualSatellite = !next.dualSatellite
			next.dirty = true
			a.islandDraft = next
			a.applyIsland60()
		}).Label("多任务双胶囊显示")
	})
	return y + h
}

// islandModulesGroup20 渲染「上岛模块与拖拽排序」（全部即时生效）。
func (a *App) islandModulesGroup20(t *tokens60, x, y, w float32) float32 {
	const headerH = themes.RowHeight44
	const rowH = themes.RowHeight56 + themes.Grid60
	cardH := headerH + float32(len(a.islandDraft.order))*rowH + themes.SpaceSM60
	card60(t, x, y, w, cardH, themes.RadiusCard60)
	heading60("上岛模块与顺序", x+themes.CardPad60, y+13, themes.TypeSectionTitle60.Size, t.text, 160)
	rightLabel60("拖动把手排序", x+w-themes.CardPad60-100, y+15, 100, themes.TypeCaption60.Size, t.secondary, false)

	modIcons := map[string]struct {
		icon  string
		color uint32
	}{
		"music":        {"music_note", t.music},
		"devices":      {"bluetooth", t.blue},
		"verification": {"mail", t.green},
		"focus":        {"timer", t.focus},
		"quota":        {"bolt", t.orange},
	}

	drag := &a.islandModuleDrag60
	for i, key := range a.islandDraft.order {
		idx := i
		modKey := key
		label := islandModuleLabels60[key]
		cursor := y + headerH + float32(i)*rowH
		if i > 0 {
			rule60(t, x+96, cursor, w-118)
		}
		if drag.key != "" && drag.target == i {
			ui.Box().Style(style.Position(style.Absolute), style.Left(x+12), style.Top(cursor+4), style.Width(w-24), style.Height(rowH-8), style.Radius(10), style.Background(Col(t.rowActive))).IgnoreInput(true)
		}

		handle := ui.ButtonBase().Key("island-module-handle-"+key).Style(style.Position(style.Absolute), style.Left(x+14), style.Top(cursor+(rowH-36)/2), style.Width(28), style.Height(36), style.Radius(8), style.Cursor(style.CursorGrab)).Label("拖动调整" + label[0] + "顺序")
		var startY float32
		handle.OnPointer(func(ev ui.PointerEvent) {
			switch ev.Kind {
			case ui.PointerPress:
				if ev.Button != 0 {
					return
				}
				*drag = islandModuleDrag60{key: modKey, target: idx}
				startY = ev.Window.Y
			case ui.PointerMove:
				if drag.key != modKey {
					return
				}
				drag.dy = ev.Window.Y - startY
				nextTarget := min(len(a.islandDraft.order)-1, max(0, idx+int(math.Round(float64(drag.dy/rowH)))))
				if nextTarget != drag.target {
					drag.target = nextTarget
				}
			case ui.PointerRelease:
				if drag.key == modKey {
					a.moveIslandModule60(idx, drag.target)
					*drag = islandModuleDrag60{}
					a.applyIsland60()
					a.requestRebuild()
				}
			case ui.PointerCancel:
				if drag.key == modKey {
					*drag = islandModuleDrag60{}
					a.requestRebuild()
				}
			}
		})
		dotColor := t.muted
		if drag.key == key {
			handle.Style(style.Background(Col(t.rowActive)), style.Cursor(style.CursorGrabbing))
			dotColor = t.blue
		} else {
			handle.Style(style.Hover(style.Background(Col(t.rowActive))))
		}
		handle.Children(func() {
			for col := 0; col < 2; col++ {
				for row := 0; row < 3; row++ {
					ui.Box().Style(style.Position(style.Absolute), style.Left(10+float32(col)*5), style.Top(10+float32(row)*6.5), style.Width(2.5), style.Height(2.5), style.Radius(1.25), style.Background(Col(dotColor))).IgnoreInput(true)
				}
			}
		})

		meta := modIcons[key]
		if meta.icon == "" {
			meta.icon, meta.color = "widgets", t.blue
		}
		// TODO(mygo 1.0): .Top(cursor + 15) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(AlphaCol(meta.color, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+48), style.Top(cursor+(rowH-36)/2), style.Width(36), style.Height(36), style.Radius(10), style.Background(AlphaCol(meta.color, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
			icon60(meta.icon, 9, 9, 18, meta.color)
		})

		textW := w - 172
		if !islandModuleHasNativeToggle60(key) {
			textW = w - 196
		}
		label60(label[0], x+96, cursor+9, themes.TypeBodyStrong60.Size, t.text, 500, textW)
		label60(label[1], x+96, cursor+31, themes.TypeCaption60.Size, t.secondary, 400, textW).Style(style.Overflow(style.Clip))
		if islandModuleHasNativeToggle60(key) {
			on := a.islandDraft.modules[key]
			// TODO(mygo 1.0): toggle60 no longer takes a context: give the key to the element it makes with .Key
			toggle60(t, x+w-themes.CardPad60-40, cursor+(rowH-24)/2, on, func() {
				a.islandDraft.modules[key] = !on
				a.islandDraft.dirty = true
				a.applyIsland60()
			}).Label(label[0])
		} else {
			chip60(t, "核心常驻", x+w-themes.CardPad60-66, cursor+(rowH-22)/2, 66, 22, t.blue, false)
		}
	}
	return y + cardH
}
