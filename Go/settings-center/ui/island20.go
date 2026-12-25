// DotIsle 2.0 × COUI 17 灵动岛首页（彻底重做内部内容与排版）。
// 告别 1.0 固定高度两栏硬挤布局，全面采用 COUI 17 的「PreferenceCategory + 24dp 无边框纯白大卡 +
// CardListGroup 舒展大行 + 28dp 粗胶囊大滑块 + 44dp 饱满胶囊按钮」范式，并将原概览的媒体控制与
// 系统实时状态以 2.0 全新视觉融入本页，同时置顶 Issue #30 新手 3 步交互速查与实操引导。
package ui

import (
	"fmt"
	"math"
	"strings"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// island20Page 渲染桌面宽屏高屏效 2.0 COUI 17 灵动岛工作台：
// 顶部紧凑新手引导条（默认收起态仅 52dp，绝不抢占首屏）→ 实时动态预览舞台 →
// 左右双栏「外观与几何（28dp 粗胶囊滑块）+ 上岛模块（拖拽排序）」一屏同框联动 → 屏幕常驻小条。
func (a *App) island20Page(x, y, w float32) float32 {
	a.ensureIslandDraft60()
	t := theme60(&a.Palette)
	const gap float32 = 14
	cursor := y

	// 1. 紧凑型新手交互速查条（默认单行 52dp 不占首屏，点展开看 3 步详情，点 30 秒教程直接真机演练）
	cursor = a.islandGuide20(&t, x, cursor, w) + gap

	// 2. 灵动岛实时动态舞台（整宽居中，高度 190dp，首屏直接与下方参数同框联动）
	const stageH float32 = 190
	a.islandPreviewCard60(&t, x, cursor, w, stageH)
	cursor += stageH + gap

	// 3. 三套场景一键预设（纯净听歌 / 桌面效率 / 游戏防误触），终结新手面对 130 开关无从下手
	cursor = a.islandPresets20(&t, x, cursor, w) + gap

	// 4. 统一灵动岛分段标签页（合并原「灵动岛」与「通用设置 → 灵动岛」，告别两处割裂）
	tabW := min(float32(540), max(float32(320), w-140))
	segmented60(&t, []string{"外观与模块", "空闲常驻条", "多屏与交互", "材质与光效", "布局编辑器"}, x, cursor, tabW, 32, a.islandBaseTab, func(i int) {
		a.islandBaseTab = i
	})
	Button60(&t, "前往扩展模块", x+w-128, cursor, 128, 32, "管理扩展模块 ›", "", 2, true, func() {
		a.navigate(PageModules60)
	})
	cursor += 44

	switch a.islandBaseTab {
	case 1:
		cursor = a.islandPersistent60(&t, x, cursor, w)
	case 2:
		cursor = a.islandMultiMonitor60(&t, x, cursor, w) + gap
		cursor = a.islandSettingsBody(&a.Palette, x, cursor, w, 2)
	case 3:
		subW := min(float32(360), w)
		segmented60(&t, []string{"尺寸与排版", "材质与取色", "光效与动效"}, x, cursor, subW, 30, a.islandAdvSubTab, func(i int) {
			a.islandAdvSubTab = i
		})
		cursor += 42
		subMap := [3]uint8{0, 1, 3} // 128=尺寸与排版, 129=材质与取色, 131=光效与动效
		subIdx := a.islandAdvSubTab
		if subIdx < 0 || subIdx >= len(subMap) {
			subIdx = 0
		}
		cursor = a.islandSettingsBody(&a.Palette, x, cursor, w, subMap[subIdx])
	case 4:
		cursor = a.islandSettingsBody(&a.Palette, x, cursor, w, 7)
	default:
		// 桌面黄金双栏：左 55% 外观与几何，右 45% 上岛模块与拖拽排序（全部即时生效！）
		if w >= 780 {
			leftW := (w - gap) * 0.55
			rightW := w - gap - leftW
			hL := a.islandAppearanceGroup20(&t, x, cursor, leftW)
			hR := a.islandModulesGroup20(&t, x+leftW+gap, cursor, rightW)
			cursor = max(hL, hR)
		} else {
			cursor = a.islandAppearanceGroup20(&t, x, cursor, w) + gap
			cursor = a.islandModulesGroup20(&t, x, cursor, w)
		}
	}
	return cursor
}

// openUnifiedIslandSetting 将原设置面板中的灵动岛子页（128..135）直接路由到统一的灵动岛主页面对应分段。
func (a *App) openUnifiedIslandSetting(tab uint8) {
	switch tab {
	case 128:
		a.islandBaseTab, a.islandAdvSubTab = 3, 0
	case 129:
		a.islandBaseTab, a.islandAdvSubTab = 3, 1
	case 130:
		a.islandBaseTab = 2
	case 131:
		a.islandBaseTab, a.islandAdvSubTab = 3, 2
	case 135:
		a.islandBaseTab = 4
	default:
		a.islandBaseTab = 0
	}
	a.navigate(PageIsland60)
}

// islandPresets20 渲染 3 套一键场景预设，帮助新用户 1 秒配好灵动岛。
func (a *App) islandPresets20(t *tokens60, x, y, w float32) float32 {
	presets := [3]struct {
		key, title, badge, desc string
	}{
		{"music", "纯净听歌党", "推荐", "聚焦实时歌词与蓝牙耳机电量，全屏自动隐藏，桌面零打扰"},
		{"productivity", "桌面效率党", "办公", "开启双胶囊多任务、验证码与设备提醒，高效协同"},
		{"gaming", "游戏防误触", "沉浸", "全屏严格静默隐藏，经典紧凑尺寸，告别甩鼠标误触发"},
	}
	const gap float32 = 12
	const cardH float32 = 76
	if w < 640 {
		curY := y
		for _, p := range presets {
			p := p
			a.renderPresetCard20(t, x, curY, w, cardH, p.key, p.title, p.badge, p.desc)
			curY += cardH + 10
		}
		return curY - 10
	}
	cw := (w - gap*2) / 3
	for i, p := range presets {
		p := p
		a.renderPresetCard20(t, x+float32(i)*(cw+gap), y, cw, cardH, p.key, p.title, p.badge, p.desc)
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
		heading60(title, 14, 13, 14, t.text, max(80, w-84)).IgnoreInput(true)
		tag := badge
		tagCol := t.secondary
		if active {
			tag = "使用中"
			tagCol = t.blue
		}
		chip60(t, tag, w-62, 11, 48, 22, tagCol, active)
		label60(desc, 14, 38, 12, t.secondary, 400, max(80, w-28)).Style(style.Overflow(style.Clip)).IgnoreInput(true)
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

// islandGuide20 渲染桌面紧凑型 COUI 17 新手引导条：默认单行 52dp 高屏效展示，点击可展开 3 步详情。
func (a *App) islandGuide20(t *tokens60, x, y, w float32) float32 {
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if !a.guideCollapsed60 {
		const h float32 = 52
		card60(t, x, y, w, h, themes.RadiusCard60)
		// TODO(mygo 1.0): .Background(Col(t.rowActive)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+16), style.Top(y+11), style.Width(30), style.Height(30), style.Radius(15), style.Background(Col(t.rowActive))).IgnoreInput(true).Children(func() {
			icon60("play_arrow", 7, 7, 16, t.blue)
		})
		heading60("上手速查", x+56, y+16, 13, t.text, 70)
		label60("点击/悬停展开 · 滚轮切活动 · 拖向屏边变侧边歌词岛 · 右键暂时隐藏", x+124, y+17, 12, t.secondary, 400, max(120, w-356)).Style(style.Overflow(style.Clip))
		Button60(t, "展开指南", x+w-218, y+10, 82, 32, "展开指南", "", 1, true, func() {
			a.guideCollapsed60 = true
		})
		Button60(t, "30 秒教程", x+w-128, y+10, 112, 32, "30 秒教程", "play_arrow", 0, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
		return y + h
	}

	const h float32 = 164
	card60(t, x, y, w, h, themes.RadiusCard60)
	// TODO(mygo 1.0): .Background(Col(t.rowActive)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+20), style.Top(y+16), style.Width(34), style.Height(34), style.Radius(17), style.Background(Col(t.rowActive))).IgnoreInput(true).Children(func() {
		icon60("play_arrow", 9, 9, 16, t.blue)
	})
	heading60("30 秒玩转点屿 · 核心手势一目了然", x+64, y+15, 15, t.text, max(160, w-320))
	label60("所有配置修改即刻生效；点右侧按钮可在屏幕顶部真实灵动岛上亲手演练", x+64, y+36, 12, t.secondary, 400, max(160, w-320)).Style(style.Overflow(style.Clip))

	Button60(t, "收起", x+w-218, y+16, 72, 32, "收起", "", 1, true, func() {
		a.guideCollapsed60 = false
	})
	Button60(t, "30 秒教程", x+w-138, y+16, 118, 32, "30 秒教程", "play_arrow", 0, true, func() {
		a.startGestureTutorial()
		a.Refresh()
	})

	steps := [3]struct {
		step, title, detail string
		color               uint32
	}{
		{"第 1 步", "点击或悬停展开", "轻点顶部胶囊展开大卡，直接切歌、拖进度条或调音量", t.blue},
		{"第 2 步", "滚轮秒切多活动", "在胶囊上滚动鼠标滚轮，在音乐、番茄钟与常驻间切换", t.focus},
		{"第 3 步", "拖边变形 / 右键隐藏", "拖向左右屏边变身侧边歌词岛；右键暂时隐藏、托盘恢复", t.green},
	}
	const gap float32 = 12
	sw := (w - 40 - gap*2) / 3
	sy := y + 66
	const sh float32 = 82
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i, s := range steps {
		sx := x + 20 + float32(i)*(sw+gap)
		// TODO(mygo 1.0): .Left(sx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(sw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(sx), style.Top(sy), style.Width(sw), style.Height(sh), style.Radius(themes.RadiusInset60), style.Background(Col(t.inset))).IgnoreInput(true)
		chip60(t, s.step, sx+12, sy+10, 56, 20, s.color, false)
		heading60(s.title, sx+12, sy+35, 13, t.text, sw-24)
		label60(s.detail, sx+12, sy+55, 12, t.secondary, 400, sw-24).Style(style.Overflow(style.Clip))
	}
	return y + h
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

// islandAppearanceGroup20 以正宗 COUI 17 CardListGroup 通栏大行 + 28dp 粗胶囊大滑块重做「外观与几何」。
func (a *App) islandAppearanceGroup20(t *tokens60, x, y, w float32) float32 {
	d := &a.islandDraft
	// 6 行高度：形态 68 + 顶距滑块 86 + 圆角滑块 86 + 双活开关 66 + 全屏隐藏 66 + 显示器 66 = 438
	const h float32 = 438
	card60(t, x, y, w, h, themes.RadiusCard60)
	curY := y

	// 行 1：岛屿形态
	label60("灵动岛形态", x+22, curY+14, 15, t.text, 500, 220)
	label60("选择屏幕顶部悬浮的标准胶囊或更轻巧的迷你形态", x+22, curY+37, 12, t.secondary, 400, w-260).Style(style.Overflow(style.Clip))
	modeIdx := 0
	if d.sizeMode == "mini" {
		modeIdx = 1
	}
	segmented60(t, []string{"标准悬浮岛", "迷你胶囊"}, x+w-212, curY+17, 190, 34, modeIdx, func(i int) {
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
	curY += 68
	rule60(t, x+22, curY, w-44)

	// 行 2：顶部悬空距（即时生效）
	label60("顶部悬空距", x+22, curY+14, 15, t.text, 500, 220)
	rightLabel60(fmt.Sprintf("%.0f px", d.topGap), x+w-22-80, curY+14, 80, 14, t.blue, true)
	slider60(t, "island-top-gap", x+22, curY+44, w-44, 24, d.topGap, 0, 32, func(value float64) {
		next := a.islandDraft
		next.topGap = math.Round(value)
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60()
	})
	curY += 86
	rule60(t, x+22, curY, w-44)

	// 行 3：展开圆角半径（即时生效）
	label60("展开卡片圆角", x+22, curY+14, 15, t.text, 500, 220)
	rightLabel60(fmt.Sprintf("%.0f px", d.cornerRadius), x+w-22-80, curY+14, 80, 14, t.blue, true)
	slider60(t, "island-corner", x+22, curY+44, w-44, 24, d.cornerRadius, 8, 48, func(value float64) {
		next := a.islandDraft
		next.cornerRadius = math.Round(value)
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60()
	})
	curY += 86
	rule60(t, x+22, curY, w-44)

	// 行 4：多任务双胶囊显示
	label60("多任务双胶囊显示", x+22, curY+13, 15, t.text, 500, w-120)
	label60("同时播歌与运行番茄钟时，自动拆出一个独立小圆岛互不遮挡", x+22, curY+36, 12, t.secondary, 400, w-120).Style(style.Overflow(style.Clip))
	toggle60(t, x+w-22-40, curY+20, d.dualSatellite, func() {
		next := a.islandDraft
		next.dualSatellite = !next.dualSatellite
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60()
	})
	curY += 66
	rule60(t, x+22, curY, w-44)

	// 行 5：全屏应用自动隐藏
	label60("全屏应用自动隐藏", x+22, curY+13, 15, t.text, 500, w-120)
	label60("全屏玩游戏或看电影时自动静默隐藏，退出全屏立即恢复", x+22, curY+36, 12, t.secondary, 400, w-120).Style(style.Overflow(style.Clip))
	toggle60(t, x+w-22-40, curY+20, d.hideFullscreen, func() {
		next := a.islandDraft
		next.hideFullscreen = !next.hideFullscreen
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60()
	})
	curY += 66
	rule60(t, x+22, curY, w-44)

	// 行 6：显示屏幕
	label60("显示所在屏幕", x+22, curY+13, 15, t.text, 500, 160)
	label60("多屏环境下指定灵动岛默认停靠的显示器", x+22, curY+36, 12, t.secondary, 400, w-270).Style(style.Overflow(style.Clip))
	a.islandDisplayPicker(x+w-22-216, curY+17, 216, 32)
	return y + h
}

// islandModulesGroup20 渲染「上岛模块与拖拽排序」（全部即时生效）。
func (a *App) islandModulesGroup20(t *tokens60, x, y, w float32) float32 {
	const headerH float32 = 52
	const rowH float32 = 72
	cardH := max(float32(438), headerH+float32(len(a.islandDraft.order))*rowH+12)
	card60(t, x, y, w, cardH, themes.RadiusCard60)
	heading60("上岛模块与顺序", x+20, y+18, 15, t.text, 160)
	rightLabel60("拖动把手排序", x+w-120, y+20, 100, 12, t.muted, false)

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

		handle := ui.ButtonBase().Key("island-module-handle-"+key).Style(style.Position(style.Absolute), style.Left(x+14), style.Top(cursor+15), style.Width(28), style.Height(36), style.Radius(8), style.Cursor(style.CursorGrab)).Label("拖动调整" + label[0] + "顺序")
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
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+48), style.Top(cursor+15), style.Width(36), style.Height(36), style.Radius(10), style.Background(AlphaCol(meta.color, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
			icon60(meta.icon, 9, 9, 18, meta.color)
		})

		textW := w - 172
		if !islandModuleHasNativeToggle60(key) {
			textW = w - 196
		}
		label60(label[0], x+96, cursor+13, 15, t.text, 500, textW)
		label60(label[1], x+96, cursor+36, 12, t.secondary, 400, textW).Style(style.Overflow(style.Clip))
		if islandModuleHasNativeToggle60(key) {
			on := a.islandDraft.modules[key]
			// TODO(mygo 1.0): toggle60 no longer takes a context: give the key to the element it makes with .Key
			toggle60(t, x+w-22-40, cursor+20, on, func() {
				a.islandDraft.modules[key] = !on
				a.islandDraft.dirty = true
				a.applyIsland60()
			}).Label(label[0])
		} else {
			chip60(t, "核心常驻", x+w-22-66, cursor+25, 66, 22, t.blue, false)
		}
	}
	return y + cardH
}
