// DotIsle v3.0「灵动岛基座 + 全扩展」扩展模块总控台。
// 将全部业务能力（影音与系统 / 效率与桌面 / 连接与智能 / 健康与生态）作为平等模块集中呈现，
// 支持按分类筛选、一键开关（关闭即释放后台资源并从侧栏隐藏）以及直达各自配置页。
package ui

import (
	"fmt"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type hubModuleSpec struct {
	id          string // 传给 extensionSetEnabled 的模块 ID；空串表示系统内建模块
	group       string
	name        string
	icon        string
	desc        string
	toggleable  bool
	isEnabled   func(a *App) bool
	onToggle    func(a *App, next bool)
	openAction  func(a *App)
	statusLabel func(a *App) string
}

func (a *App) hubModulesCatalog() []hubModuleSpec {
	return []hubModuleSpec{
		// 1. 影音与系统
		{
			id: "media", group: "影音与系统", name: "音乐与歌词", icon: "music_note",
			desc:       "封面、双语实时歌词、16+ 播放器自动识别与音乐卡片布局。",
			isEnabled:  func(a *App) bool { return true },
			openAction: func(a *App) { a.openSettings(132) },
			statusLabel: func(a *App) string {
				if a.hasTrack() {
					return "正在同步播放"
				}
				return "随基座就绪"
			},
		},
		{
			id: "notifications", group: "影音与系统", name: "通知与 IM 消息", icon: "volume_up",
			desc:        "微信/QQ/钉钉/飞书/企微通道分流、免打扰与 12 款原创提示音。",
			isEnabled:   func(a *App) bool { return true },
			openAction:  func(a *App) { a.openSettings(2) },
			statusLabel: func(a *App) string { return "通道已就绪" },
		},
		{
			id: "bluetooth", group: "影音与系统", name: "蓝牙外设提醒", icon: "bluetooth",
			desc:       "无线耳机、键盘、鼠标、手柄真实在线连接弹窗与低电量提示。",
			toggleable: true,
			isEnabled:  func(a *App) bool { return a.islandBool("DeviceRemindersEnabled", true) },
			onToggle:   func(a *App, next bool) { a.pushNative("DeviceRemindersEnabled", next) },
			openAction: func(a *App) { a.openSettings(5) },
		},

		// 2. 效率与桌面
		{
			id: "focus", group: "效率与桌面", name: "专注与待办", icon: "timer",
			desc:       "番茄钟、倒计时、秒表与今日待办清单，支持一键置顶上岛。",
			isEnabled:  func(a *App) bool { return true },
			openAction: func(a *App) { a.navigate(PageFocus60) },
			statusLabel: func(a *App) string {
				return fmt.Sprintf("今日 %d 项待办", len(a.todayTodos60()))
			},
		},
		{
			id: "shelf", group: "效率与桌面", name: "暂存架与剪贴板", icon: "widgets",
			desc:        "拖文件至屏顶自动吸住中转，及隐私保护剪贴板历史记录。",
			isEnabled:   func(a *App) bool { return true },
			openAction:  func(a *App) { a.openSettings(tabShelfClipboardInbox) },
			statusLabel: func(a *App) string { return "按需配置" },
		},
		{
			id: "widgets", group: "效率与桌面", name: "桌面小组件", icon: "folder",
			desc:       "42 款统一网格小组件（时钟/天气/网速/音乐），关闭即停组件宿主。",
			toggleable: true,
			isEnabled:  func(a *App) bool { return a.extensionEnabled(PageWidgets) },
			onToggle:   func(a *App, next bool) { a.toggleExtension("widgets", next) },
			openAction: func(a *App) {
				if a.extensionEnabled(PageWidgets) {
					a.navigate(PageWidgets)
				} else {
					a.toggleExtension("widgets", true)
				}
			},
		},

		// 3. 连接与智能
		{
			id: "quota", group: "连接与智能", name: "AI 额度与会话", icon: "bolt",
			desc:       "监控 41 个 AI 平台余量与 Claude / Codex / Gemini 编程会话审批。",
			toggleable: true,
			isEnabled:  func(a *App) bool { return a.extensionEnabled(PageQuota60) },
			onToggle:   func(a *App, next bool) { a.toggleExtension("quota", next) },
			openAction: func(a *App) {
				if a.extensionEnabled(PageQuota60) {
					a.navigate(PageQuota60)
				} else {
					a.toggleExtension("quota", true)
				}
			},
		},
		{
			id: "mail", group: "连接与智能", name: "智能邮箱与验证码", icon: "mail",
			desc:       "未读收件箱速览，收到动态验证码自动上岛一键复制并留档。",
			toggleable: true,
			isEnabled:  func(a *App) bool { return a.extensionEnabled(PageMail60) },
			onToggle:   func(a *App, next bool) { a.toggleExtension("mail", next) },
			openAction: func(a *App) {
				if a.extensionEnabled(PageMail60) {
					a.navigate(PageMail60)
				} else {
					a.toggleExtension("mail", true)
				}
			},
		},
		{
			id: "calendar", group: "连接与智能", name: "日历同步", icon: "calendar",
			desc:       "导入 .ics 或订阅 iCloud / 飞书 / Outlook，临近会议自动倒计时。",
			toggleable: true,
			isEnabled:  func(a *App) bool { return a.extensionEnabled(PageCalendar60) },
			onToggle:   func(a *App, next bool) { a.toggleExtension("calendar", next) },
			openAction: func(a *App) {
				if a.extensionEnabled(PageCalendar60) {
					a.navigate(PageCalendar60)
				} else {
					a.toggleExtension("calendar", true)
				}
			},
		},

		// 4. 健康与生态
		{
			id: "hydration", group: "健康与生态", name: "喝水提醒", icon: "water",
			desc:       "按活跃用机时长定时提醒喝水打卡，记录每日饮水量。",
			toggleable: true,
			isEnabled:  func(a *App) bool { return a.extensionEnabled(PageHydration60) },
			onToggle:   func(a *App, next bool) { a.toggleExtension("hydration", next) },
			openAction: func(a *App) {
				if a.extensionEnabled(PageHydration60) {
					a.navigate(PageHydration60)
				} else {
					a.toggleExtension("hydration", true)
				}
			},
		},
		{
			id: "sedentary", group: "健康与生态", name: "久坐提醒", icon: "stand",
			desc:       "连续用机达到设定时长后温柔提醒起身活动，守护颈椎健康。",
			toggleable: true,
			isEnabled:  func(a *App) bool { return a.extensionEnabled(PageSedentary60) },
			onToggle:   func(a *App, next bool) { a.toggleExtension("sedentary", next) },
			openAction: func(a *App) {
				if a.extensionEnabled(PageSedentary60) {
					a.navigate(PageHydration60)
				} else {
					a.toggleExtension("sedentary", true)
				}
			},
		},
		{
			id: "plugins", group: "健康与生态", name: "第三方插件与 API", icon: "puzzle",
			desc:        "导入社区插件包或通过本地 HTTP API 将自定义卡片推送上岛。",
			isEnabled:   func(a *App) bool { return true },
			openAction:  func(a *App) { a.openSettings(tabExtensions) },
			statusLabel: func(a *App) string { return "生态管理" },
		},
	}
}

// modulesHubPage 渲染 v3.0「扩展模块」总览与一键启停画廊。
func (a *App) modulesHubPage(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	catalog := a.hubModulesCatalog()
	const gap float32 = 14
	cursor := y

	// 顶部说明横幅
	enabledCnt := 0
	for _, m := range catalog {
		if m.isEnabled(a) {
			enabledCnt++
		}
	}
	const bannerH float32 = 64
	card60(&t, x, cursor, w, bannerH, themes.RadiusCard60)
	heading60("灵动岛是基座，按需插拔你需要的功能模块", x+18, cursor+13, 14, t.text, max(160, w-140))
	label60("打开的模块自动出现在左侧导航栏；关闭的模块彻底停止后台监听，零内存占用。", x+18, cursor+36, 12, t.secondary, 400, max(160, w-140)).Style(s.Overflow(s.Clip))
	chip60(&t, fmt.Sprintf("已开 %d / %d", enabledCnt, len(catalog)), x+w-102, cursor+21, 84, 24, t.blue, false)
	cursor += bannerH + gap

	// 分类筛选条
	filters := []string{"全部", "影音与系统", "效率与桌面", "连接与智能", "健康与生态"}
	fx := x
	for i, name := range filters {
		bw := textWidth60(name, 13) + 24
		selected := a.modulesFilter20 == i
		// TODO(mygo 1.0): .Width(bw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		btn := ui.ButtonBase().Key(fmt.Sprintf("mod-hub-filter-%d", i)).Style(s.Position(s.Absolute), s.Left(fx), s.Top(cursor), s.Width(bw), s.Height(30), s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer)).Label("筛选 " + name)
		if selected {
			btn.Style(s.Background(Col(t.rowActive)))
		} else {
			btn.Style(
				s.Background(Col(t.surface)),
				s.BorderWidth(1),
				s.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)),
				s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))),
			)
		}
		btn.OnClick(func() {
			a.modulesFilter20 = i
			a.requestRebuild()
		})
		ink, weight := t.secondary, 500
		if selected {
			ink, weight = t.blue, 600
		}
		btn.Children(func() {
			centered60(name, 0, 0, bw, 30, 13, ink, weight).IgnoreInput(true)
		})
		fx += bw + 8
	}
	cursor += 42

	// 按分组渲染 2 列卡片网格
	groups := filters[1:]
	if a.modulesFilter20 > 0 && a.modulesFilter20 < len(filters) {
		groups = []string{filters[a.modulesFilter20]}
	}
	cols := 2
	if w < 660 {
		cols = 1
	}
	colW := (w - float32(cols-1)*gap) / float32(cols)
	const cardH float32 = 122

	for _, g := range groups {
		var items []hubModuleSpec
		for _, m := range catalog {
			if m.group == g {
				items = append(items, m)
			}
		}
		if len(items) == 0 {
			continue
		}
		cursor = couiCategory60(&t, g, x-12, cursor, w)
		for i, m := range items {
			m := m
			col := i % cols
			row := i / cols
			cx := x + float32(col)*(colW+gap)
			cy := cursor + float32(row)*(cardH+gap)
			on := m.isEnabled(a)
			card60(&t, cx, cy, colW, cardH, themes.RadiusCard60)

			// 图标 + 名称 + 状态点
			// TODO(mygo 1.0): .Left(cx + 16) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(cy + 16) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(s.Position(s.Absolute), s.Left(cx+16), s.Top(cy+16), s.Width(32), s.Height(32), s.Radius(8), s.Background(Col(t.inset))).IgnoreInput(true).Children(func() {
				iconColor := t.secondary
				if on {
					iconColor = t.blue
				}
				icon60(m.icon, 8, 8, 16, iconColor)
			})
			heading60(m.name, cx+58, cy+16, 14, t.text, max(80, colW-130)).Style(s.Overflow(s.Clip))
			label60(m.desc, cx+58, cy+38, 12, t.secondary, 400, max(100, colW-74)).Style(s.Overflow(s.Clip))

			if m.toggleable {
				available := (a.Connected || a.onCommand != nil) && !a.extensionPending[m.id]
				// TODO(mygo 1.0): toggle60 no longer takes a context: give the key to the element it makes with .Key
				toggle60(&t, cx+colW-56, cy+16, on, func() {
					if available && m.onToggle != nil {
						m.onToggle(a, !on)
					}
				}).Label(m.name).Disabled(!available)
			}

			// 底部状态 + 配置入口
			rule60(&t, cx+16, cy+cardH-40, colW-32)
			statusTxt := "未启用 · 零后台占用"
			statusCol := t.muted
			if m.statusLabel != nil {
				statusTxt = m.statusLabel(a)
				statusCol = t.green
			} else if on {
				statusTxt = "运行中 · 已显示在侧栏"
				statusCol = t.green
			}
			label60(statusTxt, cx+16, cy+cardH-28, 12, statusCol, 500, colW-118).Style(s.Overflow(s.Clip))

			actText := "打开配置 ›"
			if m.toggleable && !on {
				actText = "启用并配置 ›"
			}
			Button60(&t, "配置"+m.name, cx+colW-104, cy+cardH-35, 92, 28, actText, "", 2, true, func() {
				if m.openAction != nil {
					m.openAction(a)
				}
			})
		}
		rows := (len(items) + cols - 1) / cols
		cursor += float32(rows)*(cardH+gap) + 6
	}
	return cursor
}
