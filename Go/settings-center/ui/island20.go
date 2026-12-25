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
	"github.com/egoist/mygo/ui"
)

// island20Page 渲染桌面宽屏高屏效 2.0 COUI 17 灵动岛工作台：
// 顶部紧凑新手引导条（默认收起态仅 52dp，绝不抢占首屏）→ 实时动态预览舞台 →
// 左右双栏「外观与几何（28dp 粗胶囊滑块）+ 上岛模块（拖拽排序）」一屏同框联动 → 屏幕常驻小条。
func (a *App) island20Page(c *ui.Context, x, y, w float32) float32 {
	a.ensureIslandDraft60()
	t := theme60(&a.Palette)
	const gap float32 = 14
	cursor := y

	// 1. 紧凑型新手交互速查条（默认单行 52dp 不占首屏，点展开看 3 步详情，点 30 秒教程直接真机演练）
	cursor = a.islandGuide20(c, &t, x, cursor, w) + gap

	// 2. 灵动岛实时动态舞台（整宽居中，高度 190dp，首屏直接与下方参数同框联动）
	const stageH float32 = 190
	a.islandPreviewCard60(c, &t, x, cursor, w, stageH)
	cursor += stageH + gap

	// 3. 三套场景一键预设（纯净听歌 / 桌面效率 / 游戏防误触），终结新手面对 130 开关无从下手
	cursor = a.islandPresets20(c, &t, x, cursor, w) + gap

	// 4. 基座分段标签页（避免超长一屏堆叠，按场景清晰切换）
	tabW := min(float32(390), w)
	segmented60(c, &t, []string{"外观与模块", "空闲常驻条", "多屏与交互"}, x, cursor, tabW, 32, a.islandBaseTab, func(i int) {
		a.islandBaseTab = i
	})
	Button60(c, &t, "前往扩展模块", x+w-128, cursor, 128, 32, "管理扩展模块 ›", "", 2, true, func() {
		a.navigate(PageModules60)
	})
	cursor += 44

	switch a.islandBaseTab {
	case 1:
		cursor = a.islandPersistent60(c, &t, x, cursor, w)
	case 2:
		cursor = a.islandMultiMonitor60(c, &t, x, cursor, w) + gap
		// 引导进入完整停靠形态与手势细节
		const tipH float32 = 64
		card60(c, &t, x, cursor, w, tipH, themes.RadiusCard60)
		heading60(c, "停靠形态、材质取色与高阶手势", x+18, cursor+13, 14, t.text, max(160, w-180))
		label60(c, "支持顶栏/侧边/任务栏自由拖拽变形，也可在通用设置里微调材质与动画曲线。", x+18, cursor+36, 12, t.secondary, 400, max(160, w-180)).Clip()
		Button60(c, &t, "打开高阶设置", x+w-126, cursor+16, 108, 32, "展开高阶设置", "", 1, true, func() {
			a.openSettings(130)
		})
		cursor += tipH
	default:
		// 桌面黄金双栏：左 55% 外观与几何，右 45% 上岛模块与拖拽排序（全部即时生效！）
		if w >= 780 {
			leftW := (w - gap) * 0.55
			rightW := w - gap - leftW
			hL := a.islandAppearanceGroup20(c, &t, x, cursor, leftW)
			hR := a.islandModulesGroup20(c, &t, x+leftW+gap, cursor, rightW)
			cursor = max(hL, hR)
		} else {
			cursor = a.islandAppearanceGroup20(c, &t, x, cursor, w) + gap
			cursor = a.islandModulesGroup20(c, &t, x, cursor, w)
		}
	}
	return cursor
}

// islandPresets20 渲染 3 套一键场景预设，帮助新用户 1 秒配好灵动岛。
func (a *App) islandPresets20(c *ui.Context, t *tokens60, x, y, w float32) float32 {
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
			a.renderPresetCard20(c, t, x, curY, w, cardH, p.key, p.title, p.badge, p.desc)
			curY += cardH + 10
		}
		return curY - 10
	}
	cw := (w - gap*2) / 3
	for i, p := range presets {
		p := p
		a.renderPresetCard20(c, t, x+float32(i)*(cw+gap), y, cw, cardH, p.key, p.title, p.badge, p.desc)
	}
	return y + cardH
}

func (a *App) renderPresetCard20(c *ui.Context, t *tokens60, x, y, w, h float32, key, title, badge, desc string) {
	active := a.activePreset20 == key
	btn := ui.ButtonBase(c).Key("island-preset-" + key).Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(themes.RadiusCard60).Label("场景预设 " + title).Cursor(ui.CursorPointer)
	btn.Background(Col(t.surface))
	if active {
		btn.Border(1.5, Col(t.blue))
	} else if btn.Hovered() {
		btn.Border(1, Col(t.blue))
	} else if t.highContrast {
		btn.Border(1, Col(t.border))
	} else {
		btn.Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
	}
	if btn.Clicked() {
		a.applyScenePreset20(key)
	}
	btn.Children(func() {
		heading60(c, title, 14, 13, 14, t.text, max(80, w-84)).IgnoreInput(true)
		tag := badge
		tagCol := t.secondary
		if active {
			tag = "使用中"
			tagCol = t.blue
		}
		chip60(c, t, tag, w-62, 11, 48, 22, tagCol, active)
		label60(c, desc, 14, 38, 12, t.secondary, 400, max(80, w-28)).Clip().IgnoreInput(true)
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
func (a *App) islandGuide20(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	if !a.guideCollapsed60 {
		const h float32 = 52
		card60(c, t, x, y, w, h, themes.RadiusCard60)
		ui.Box(c).Absolute().Left(x + 16).Top(y + 11).Width(30).Height(30).Radius(15).
			Background(Col(t.rowActive)).IgnoreInput(true).Children(func() {
			icon60(c, "play_arrow", 7, 7, 16, t.blue)
		})
		heading60(c, "上手速查", x+56, y+16, 13, t.text, 70)
		label60(c, "点击/悬停展开 · 滚轮切活动 · 拖向屏边变侧边歌词岛 · 右键暂时隐藏", x+124, y+17, 12, t.secondary, 400, max(120, w-356)).Clip()
		Button60(c, t, "展开指南", x+w-218, y+10, 82, 32, "展开指南", "", 1, true, func() {
			a.guideCollapsed60 = true
		})
		Button60(c, t, "30 秒教程", x+w-128, y+10, 112, 32, "30 秒教程", "play_arrow", 0, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
		return y + h
	}

	const h float32 = 164
	card60(c, t, x, y, w, h, themes.RadiusCard60)
	ui.Box(c).Absolute().Left(x + 20).Top(y + 16).Width(34).Height(34).Radius(17).
		Background(Col(t.rowActive)).IgnoreInput(true).Children(func() {
		icon60(c, "play_arrow", 9, 9, 16, t.blue)
	})
	heading60(c, "30 秒玩转点屿 · 核心手势一目了然", x+64, y+15, 15, t.text, max(160, w-320))
	label60(c, "所有配置修改即刻生效；点右侧按钮可在屏幕顶部真实灵动岛上亲手演练", x+64, y+36, 12, t.secondary, 400, max(160, w-320)).Clip()

	Button60(c, t, "收起", x+w-218, y+16, 72, 32, "收起", "", 1, true, func() {
		a.guideCollapsed60 = false
	})
	Button60(c, t, "30 秒教程", x+w-138, y+16, 118, 32, "30 秒教程", "play_arrow", 0, true, func() {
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
	for i, s := range steps {
		sx := x + 20 + float32(i)*(sw+gap)
		ui.Box(c).Absolute().Left(sx).Top(sy).Width(sw).Height(sh).Radius(themes.RadiusInset60).
			Background(Col(t.inset)).IgnoreInput(true)
		chip60(c, t, s.step, sx+12, sy+10, 56, 20, s.color, false)
		heading60(c, s.title, sx+12, sy+35, 13, t.text, sw-24)
		label60(c, s.detail, sx+12, sy+55, 12, t.secondary, 400, sw-24).Clip()
	}
	return y + h
}

// islandMedia20 以 COUI 17 现代水平宽幅卡片重做媒体播放与歌词控制（原概览音乐卡的 2.0 升级版）。
func (a *App) islandMedia20(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	const h float32 = 148
	card60(c, t, x, y, w, h, themes.RadiusCard60)

	// 左侧 96×96 圆角专辑封面
	const cover float32 = 96
	cx, cy := x+22, y+(h-cover)/2
	if bmp := a.coverBitmap(); bmp != nil {
		ui.Image(c, bmp).Absolute().Left(cx).Top(cy).Width(cover).Height(cover).Fit(ui.Cover).Radius(18)
	} else {
		ui.Box(c).Absolute().Left(cx).Top(cy).Width(cover).Height(cover).Radius(18).
			Background(Col(t.inset)).Children(func() {
			icon60(c, "music_note", cover/2-15, cover/2-15, 30, t.muted)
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
	ui.Box(c).Absolute().Left(midX).Top(y + 24).Width(7).Height(7).Radius(3.5).Background(Col(dot)).IgnoreInput(true)
	label60(c, status+" · "+pillText, midX+13, y+19, 12, t.secondary, 500, midW-16).Clip()
	heading60(c, title, midX, y+42, 18, t.text, midW).Clip()
	label60(c, sub, midX, y+68, 13, t.secondary, 400, midW).Clip()

	// 进度条与时间（保留「概览播放进度」无障碍标签以兼容自动化测试）
	dur, _ := stateFloat(a.State, "duration")
	pos, _ := stateFloat(a.State, "position")
	frac := 0.0
	if dur > 0 {
		frac = clamp01(pos / dur)
	}
	canSeek := hasTrack && a.Connected && a.State["canSeek"] == true && dur > 0
	a.overviewSeekbar60(c, t, midX, y+98, midW, 18, frac, canSeek, func(f float64) {
		a.command("media", map[string]any{"action": "seek", "seconds": f * dur})
	})
	label60(c, clock60(pos), midX, y+118, 12, t.muted, 400, 64)
	rightLabel60(c, clock60(dur), midX+midW-64, y+118, 64, 12, t.muted, false)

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
		btn := ui.ButtonBase(c).Key("media20-" + ctrl.action).Absolute().
			Left(cxBtn).Top(by).Width(ctrl.size).Height(ctrl.size).Radius(ctrl.size / 2).
			Label(ctrl.label).Cursor(ui.CursorPointer)
		ink := t.text
		if ctrl.primary {
			if hasTrack {
				btn.Background(Col(t.blue))
				ink = t.onBlue
			} else {
				btn.Background(Col(t.inset))
				ink = t.muted
			}
		} else {
			btn.Background(Col(t.inset))
			if !hasTrack {
				ink = t.muted
			} else if btn.Hovered() {
				btn.Background(Col(t.control))
			}
		}
		if !hasTrack {
			btn.Disabled(true).DimDisabled(false)
		} else if btn.Clicked() {
			a.command("media", map[string]any{"action": ctrl.action})
		}
		btn.Children(func() {
			drawMusicControl60(c, ctrl.idx, ink, playing)
		})
		cxBtn += ctrl.size + 12
	}
	return y + h
}

// islandStatusGroup20 以 COUI 17 CardListGroup 偏好行重做系统实时状态（天气城市可点、电池/CPU/内存、快捷设置直达）。
func (a *App) islandStatusGroup20(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	const rowH float32 = 62
	const rows = 3
	cardH := rowH * rows
	card60(c, t, x, y, w, cardH, themes.RadiusCard60)

	// 行 1：所在城市与天气（点击直接打开城市设置弹窗，保留「设置天气城市」无障碍标签）
	weather, _ := a.State["weather"].(map[string]any)
	city := strings.TrimSpace(a.configuredWeatherCity())
	weatherVal := weatherLabel60(weather)
	if city == "" && weatherVal == "" {
		weatherVal = "未设置城市 · 点击配置"
	} else if weatherVal == "" {
		weatherVal = city
	}
	r0 := ui.ButtonBase(c).Key("status20-weather").Absolute().Left(x).Top(y).Width(w).Height(rowH).
		Radius(themes.RadiusCard60).Label("设置天气城市").Cursor(ui.CursorPointer)
	if r0.Hovered() {
		r0.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
	}
	if r0.Clicked() {
		a.cityPrompt = &cityPromptState{text: a.configuredWeatherCity()}
		a.Refresh()
	}
	r0.Children(func() {
		ui.Box(c).Absolute().Left(20).Top(13).Width(36).Height(36).Radius(12).
			Background(AlphaCol(t.orange, t.spec.SemIconBgAlpha())).IgnoreInput(true).Children(func() {
			icon60(c, "light_mode", 9, 9, 18, t.orange)
		})
		label60(c, "天气与所在城市", 68, 12, 15, t.text, 500, 200).IgnoreInput(true)
		label60(c, "用于在灵动岛常驻条与桌面组件中显示实时温度", 68, 35, 12, t.secondary, 400, w-300).Clip().IgnoreInput(true)
		rightLabel60(c, weatherVal+"  ›", w-240, 21, 220, 13, t.secondary, false).IgnoreInput(true)
	})

	// 行 2：实时硬件负载（CPU / 内存 / 电量）
	y1 := y + rowH
	rule60(c, t, x+68, y1, w-88)
	metrics, _ := a.State["systemMetrics"].(map[string]any)
	cpu, _ := stateFloat(metrics, "cpuPercent")
	mem, _ := stateFloat(metrics, "memoryPercent")
	bat, _ := a.State["battery"].(map[string]any)
	batPct, hasBat := stateFloat(bat, "percent")
	sysVal := fmt.Sprintf("CPU %.0f%% · 内存 %.0f%%", cpu, mem)
	if hasBat && batPct >= 0 {
		sysVal += fmt.Sprintf(" · 电量 %.0f%%", batPct)
	}
	ui.Box(c).Absolute().Left(x + 20).Top(y1 + 13).Width(36).Height(36).Radius(12).
		Background(AlphaCol(t.green, t.spec.SemIconBgAlpha())).IgnoreInput(true).Children(func() {
		icon60(c, "bolt", 9, 9, 18, t.green)
	})
	label60(c, "系统实时负载与电量", x+68, y1+12, 15, t.text, 500, 220)
	label60(c, "同步自原生内核，可按需在上方开启常驻监控显示", x+68, y1+35, 12, t.secondary, 400, w-320).Clip()
	rightLabel60(c, sysVal, x+w-260, y1+21, 240, 13, t.secondary, false)

	// 行 3：高频设置快捷直达（解决 Issue #30 找不到各项设置藏在哪的问题）
	y2 := y + rowH*2
	rule60(c, t, x+68, y2, w-88)
	ui.Box(c).Absolute().Left(x + 20).Top(y2 + 13).Width(36).Height(36).Radius(12).
		Background(AlphaCol(t.blue, t.spec.SemIconBgAlpha())).IgnoreInput(true).Children(func() {
		icon60(c, "settings", 9, 9, 18, t.blue)
	})
	label60(c, "常用进阶设置直达", x+68, y2+12, 15, t.text, 500, 180)
	label60(c, "直达歌词来源、通知筛选与灵动岛材质动效", x+68, y2+35, 12, t.secondary, 400, w-400).Clip()
	Button60(c, t, "音乐歌词设置", x+w-316, y2+14, 92, 34, "音乐歌词", "", 1, true, func() {
		a.openSettings(132)
	})
	Button60(c, t, "通知提醒设置", x+w-216, y2+14, 92, 34, "通知提醒", "", 1, true, func() {
		a.openSettings(2)
	})
	Button60(c, t, "材质与动效", x+w-116, y2+14, 96, 34, "材质动效", "", 1, true, func() {
		a.openSettings(129)
	})

	return y + cardH
}

// islandAppearanceGroup20 以正宗 COUI 17 CardListGroup 通栏大行 + 28dp 粗胶囊大滑块重做「外观与几何」。
func (a *App) islandAppearanceGroup20(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	d := &a.islandDraft
	// 6 行高度：形态 68 + 顶距滑块 86 + 圆角滑块 86 + 双活开关 66 + 全屏隐藏 66 + 显示器 66 = 438
	const h float32 = 438
	card60(c, t, x, y, w, h, themes.RadiusCard60)
	curY := y

	// 行 1：岛屿形态
	label60(c, "灵动岛形态", x+22, curY+14, 15, t.text, 500, 220)
	label60(c, "选择屏幕顶部悬浮的标准胶囊或更轻巧的迷你形态", x+22, curY+37, 12, t.secondary, 400, w-260).Clip()
	modeIdx := 0
	if d.sizeMode == "mini" {
		modeIdx = 1
	}
	segmented60(c, t, []string{"标准悬浮岛", "迷你胶囊"}, x+w-212, curY+17, 190, 34, modeIdx, func(i int) {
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
	rule60(c, t, x+22, curY, w-44)

	// 行 2：顶部悬空距（即时生效）
	label60(c, "顶部悬空距", x+22, curY+14, 15, t.text, 500, 220)
	rightLabel60(c, fmt.Sprintf("%.0f px", d.topGap), x+w-22-80, curY+14, 80, 14, t.blue, true)
	slider60(c, t, "island-top-gap", x+22, curY+44, w-44, 24, d.topGap, 0, 32, func(value float64) {
		next := a.islandDraft
		next.topGap = math.Round(value)
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60()
	})
	curY += 86
	rule60(c, t, x+22, curY, w-44)

	// 行 3：展开圆角半径（即时生效）
	label60(c, "展开卡片圆角", x+22, curY+14, 15, t.text, 500, 220)
	rightLabel60(c, fmt.Sprintf("%.0f px", d.cornerRadius), x+w-22-80, curY+14, 80, 14, t.blue, true)
	slider60(c, t, "island-corner", x+22, curY+44, w-44, 24, d.cornerRadius, 8, 48, func(value float64) {
		next := a.islandDraft
		next.cornerRadius = math.Round(value)
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60()
	})
	curY += 86
	rule60(c, t, x+22, curY, w-44)

	// 行 4：多任务双胶囊显示
	label60(c, "多任务双胶囊显示", x+22, curY+13, 15, t.text, 500, w-120)
	label60(c, "同时播歌与运行番茄钟时，自动拆出一个独立小圆岛互不遮挡", x+22, curY+36, 12, t.secondary, 400, w-120).Clip()
	toggle60(c, t, x+w-22-40, curY+20, d.dualSatellite, func() {
		next := a.islandDraft
		next.dualSatellite = !next.dualSatellite
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60()
	})
	curY += 66
	rule60(c, t, x+22, curY, w-44)

	// 行 5：全屏应用自动隐藏
	label60(c, "全屏应用自动隐藏", x+22, curY+13, 15, t.text, 500, w-120)
	label60(c, "全屏玩游戏或看电影时自动静默隐藏，退出全屏立即恢复", x+22, curY+36, 12, t.secondary, 400, w-120).Clip()
	toggle60(c, t, x+w-22-40, curY+20, d.hideFullscreen, func() {
		next := a.islandDraft
		next.hideFullscreen = !next.hideFullscreen
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60()
	})
	curY += 66
	rule60(c, t, x+22, curY, w-44)

	// 行 6：显示屏幕
	label60(c, "显示所在屏幕", x+22, curY+13, 15, t.text, 500, 160)
	label60(c, "多屏环境下指定灵动岛默认停靠的显示器", x+22, curY+36, 12, t.secondary, 400, w-270).Clip()
	a.islandDisplayPicker(c, x+w-22-216, curY+17, 216, 32)
	return y + h
}

// islandModulesGroup20 渲染「上岛模块与拖拽排序」（全部即时生效）。
func (a *App) islandModulesGroup20(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	const headerH float32 = 52
	const rowH float32 = 72
	cardH := max(float32(438), headerH+float32(len(a.islandDraft.order))*rowH+12)
	card60(c, t, x, y, w, cardH, themes.RadiusCard60)
	heading60(c, "上岛模块与顺序", x+20, y+18, 15, t.text, 160)
	rightLabel60(c, "拖动把手排序", x+w-120, y+20, 100, 12, t.muted, false)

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
		label := islandModuleLabels60[key]
		cursor := y + headerH + float32(i)*rowH
		if i > 0 {
			rule60(c, t, x+96, cursor, w-118)
		}
		if drag.key != "" && drag.target == i {
			ui.Box(c).Absolute().Left(x + 12).Top(cursor + 4).Width(w - 24).Height(rowH - 8).
				Radius(10).Background(Col(t.rowActive)).IgnoreInput(true)
		}

		handle := ui.ButtonBase(c.Key("island-module-handle-" + key)).Absolute().
			Left(x + 14).Top(cursor + 15).Width(28).Height(36).Radius(8).
			Label("拖动调整" + label[0] + "顺序").Cursor(ui.CursorGrab)
		handle.HandleInput(func(ev ui.InputEvent) bool {
			if ev.Kind == ui.InputPointerUp && ev.Canceled && drag.key == key {
				*drag = islandModuleDrag60{}
			}
			return false
		})
		if _, dy, held := handle.Dragged(); held {
			if drag.key != key {
				*drag = islandModuleDrag60{key: key, target: i}
			}
			drag.dy += dy
			drag.target = min(len(a.islandDraft.order)-1, max(0, i+int(math.Round(float64(drag.dy/rowH)))))
			handle.Cursor(ui.CursorGrabbing)
		} else if drag.key == key {
			a.moveIslandModule60(i, drag.target)
			*drag = islandModuleDrag60{}
			a.applyIsland60()
			c.AnimationFrame()
		}
		dotColor := t.muted
		if drag.key == key || handle.Hovered() {
			handle.Background(Col(t.rowActive))
			dotColor = t.blue
		}
		handle.Children(func() {
			for col := 0; col < 2; col++ {
				for row := 0; row < 3; row++ {
					ui.Box(c).Absolute().Left(10 + float32(col)*5).Top(10 + float32(row)*6.5).
						Width(2.5).Height(2.5).Radius(1.25).Background(Col(dotColor)).IgnoreInput(true)
				}
			}
		})

		meta := modIcons[key]
		if meta.icon == "" {
			meta.icon, meta.color = "widgets", t.blue
		}
		ui.Box(c).Absolute().Left(x + 48).Top(cursor + 15).Width(36).Height(36).Radius(10).
			Background(AlphaCol(meta.color, t.spec.SemIconBgAlpha())).IgnoreInput(true).Children(func() {
			icon60(c, meta.icon, 9, 9, 18, meta.color)
		})

		textW := w - 172
		if !islandModuleHasNativeToggle60(key) {
			textW = w - 196
		}
		label60(c, label[0], x+96, cursor+13, 15, t.text, 500, textW)
		label60(c, label[1], x+96, cursor+36, 12, t.secondary, 400, textW).Clip()
		if islandModuleHasNativeToggle60(key) {
			on := a.islandDraft.modules[key]
			toggle60(c.Key("island-module-toggle-"+key), t, x+w-22-40, cursor+20, on, func() {
				a.islandDraft.modules[key] = !on
				a.islandDraft.dirty = true
				a.applyIsland60()
			}).Label(label[0])
		} else {
			chip60(c, t, "核心常驻", x+w-22-66, cursor+25, 66, 22, t.blue, false)
		}
	}
	return y + cardH
}
