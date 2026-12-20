// Unified settings registry: single source of truth for Pages60 routes,
// settings categories, sections, and individual setting controls.
package ui

import (
	"slices"
	"strings"

	"dotisle/settings/i18n"
)

const (
	tabExtensions       uint8 = 10
	tabWeatherDaily     uint8 = 11
	tabHotkeysReminders uint8 = 12
	tabIslandOverview   uint8 = 136
)

type settingControl struct {
	tab      uint8
	key      string
	label    string
	keywords string
	targetID string
	extPage  int
}

type settingSection struct {
	tab                uint8
	name, detail, tags string
	controls           []settingControl
}

type settingCategory struct {
	name, icon string
	sections   []settingSection
}

type pageRoute60 struct {
	page     int
	name     string
	icon     string
	detail   string
	keywords string
}

type settingsSearchItem struct {
	tab      uint8
	title    string
	subtitle string
	icon     string
	targetID string
}

type paletteMatchKind uint8

const (
	paletteMatchPage paletteMatchKind = iota
	paletteMatchSection
	paletteMatchControl
)

type paletteMatch struct {
	kind     paletteMatchKind
	page     int
	tab      uint8
	title    string
	subtitle string
	icon     string
	targetID string
}

// pages60Routes enumerates the consolidated top-level Shell60 routes.
// Island configuration lives in the top-level PageIsland60 hub with instant apply.
var pages60Routes = []pageRoute60{
	{PageOverview60, "概览", "overview", "音乐、用机时长、待办、专注与日历", "首页 主页 卡片 overview home"},
	{PageIsland60, "灵动岛", "island", "所有更改即时生效", "灵动岛 预览 常驻 悬空距 圆角 卫星岛 模块 排序 动效 材质 island"},
	{PageFocus60, "专注与待办", "timer", "番茄钟、倒计时、秒表与今日待办", "计时 专注 待办 番茄钟 流程 focus timer todo"},
	{PageWidgets, "桌面组件", "folder", "把时间、音乐与小事，轻轻放到桌面。", "小组件 桌面 组件 widgets"},
	{PageSettings, "系统设置", "settings", "外观、通知与日常偏好，一个地方就好。", "设置 偏好 settings preferences"},
	{PageQuota60, "AI 额度", "bolt", "检查已接入的 AI 服务额度与余额。", "AI 额度 配额 余额 quota"},
	{PageMail60, "邮箱验证", "mail", "只读检查已连接邮箱中的新邮件。", "邮箱 验证码 IMAP mail otp"},
	{PageHydration60, "喝水提醒", "water", "按活跃用机时间提醒喝水，并记录饮水量。", "喝水 饮水 补水 hydration water"},
	{PageSedentary60, "久坐提醒", "stand", "达到连续用机时长后提醒起身。", "久坐 起身 活动 sedentary stand"},
}

var settingsCategories = []settingCategory{
	{"通用与窗口", "settings", []settingSection{
		{
			tab:    4,
			name:   "启动与窗口",
			detail: "启动行为、开场动画、默认启动页与紧凑尺寸。",
			tags:   "开机 开机启动 问候 开场动画 托盘 关闭 隐藏 启动页 紧凑",
			controls: []settingControl{
				{4, "AutoStart", "开机启动", "登录 Windows 自启 托盘 autostart", "AutoStart", 0},
				{4, "StartupSignatureEnabled", "设置开场动画", "字标 落墨 开场 动画 signature", "StartupSignatureEnabled", 0},
				{4, "StartupGreetingEnabled", "开机问候", "昨日用机时长 今日天气 问候 greeting", "StartupGreetingEnabled", 0},
				{4, "ControlCenterStartPage", "控制中心打开页面", "启动页 默认页面 start page", "ControlCenterStartPage", 0},
				{4, "Language", "界面语言", "语言 language english 中文 简体中文 locale", "Language", 0},
			},
		},
		{
			tab:    tabWeatherDaily,
			name:   "天气与日常",
			detail: "所在城市、降水降雪提醒与本机用机时长。",
			tags:   "所在城市 城市 天气 降水 降雪 用机时长",
			controls: []settingControl{
				{tabWeatherDaily, "WeatherCity", "所在城市", "天气 定位 城市 降水 weather city", "WeatherCity", 0},
				{tabWeatherDaily, "WeatherAlertsEnabled", "降水与降雪提醒", "天气 降雨 降雪 提醒 weather alert", "WeatherAlertsEnabled", 0},
			},
		},
		{
			tab:    tabHotkeysReminders,
			name:   "快捷键与提醒",
			detail: "一句话快速提醒与全局快捷键设置。",
			tags:   "提醒 快捷键 全局 展开 隐藏 切换 hotkey",
			controls: []settingControl{
				{tabHotkeysReminders, "QuickReminderHotkey", "全局快捷键", "快速提醒 快捷键 hotkey", "QuickReminderHotkey", 0},
				{tabHotkeysReminders, "IslandExpandHotkey", "展开 / 收起灵动岛", "灵动岛 快捷键 展开 收起 hotkey", "IslandExpandHotkey", 0},
				{tabHotkeysReminders, "IslandToggleVisibleHotkey", "显示 / 隐藏灵动岛", "灵动岛 快捷键 显示 隐藏 hotkey", "IslandToggleVisibleHotkey", 0},
				{tabHotkeysReminders, "IslandCycleHotkey", "切换岛面活动", "灵动岛 快捷键 切换 活动 hotkey", "IslandCycleHotkey", 0},
			},
		},
		{
			tab:    tabCalendarSync,
			name:   "日历同步",
			detail: "ICS 订阅链接、CalDAV 同步间隔与日程提前提醒。",
			tags:   "日历 ICS CalDAV 订阅 会议 提醒 calendar sync",
			controls: []settingControl{
				{tabCalendarSync, "CalendarSync.enabled", "启用日历同步", "日历 ICS CalDAV 同步 calendar", "CalendarSync.enabled", 0},
				{tabCalendarSync, "CalendarSync.oneClickJoinEnabled", "一键入会链接", "会议 链接 一键入会 meeting join", "CalendarSync.oneClickJoinEnabled", 0},
			},
		},
		{
			tab:    tabConfigBackup,
			name:   "配置备份与重置",
			detail: "导出/导入 JSON 配置备份或恢复出厂默认设置。",
			tags:   "备份 导出 导入 恢复出厂 重置 settings backup export import reset",
			controls: []settingControl{
				{tabConfigBackup, "ConfigBackupExport", "导出配置备份", "导出 JSON 备份 export backup", "ConfigBackupExport", 0},
				{tabConfigBackup, "ConfigBackupImport", "导入配置备份", "导入 JSON 恢复 import backup", "ConfigBackupImport", 0},
				{tabConfigBackup, "ConfigFactoryReset", "恢复出厂设置", "重置 默认设置 factory reset", "ConfigFactoryReset", 0},
			},
		},
	}},
	{"控制中心外观", "light_mode", []settingSection{
		{
			tab:    0,
			name:   "主题与背景",
			detail: "选择明暗主题、动态取色与窗口背景。",
			tags:   "颜色 深色 浅色 壁纸 背景 莫奈 主题",
			controls: []settingControl{
				{0, "SettingsTheme", "外观模式", "界面主题 浅色 深色 跟随系统 theme dark light", "SettingsTheme", 0},
				{0, "DynamicColorHighContrast", "增强颜色对比", "高对比度 辨识度 contrast", "DynamicColorHighContrast", 0},
				{0, "Animation", "减少动态效果", "动效 动画 过渡 animation reduce motion", "Animation", 0},
				{0, "BackgroundImage", "自定义图片背景", "壁纸 背景图片 透明度 磨砂度 background wallpaper", "BackgroundImage", 0},
			},
		},
	}},
	{"音乐与歌词", "music_note", []settingSection{
		{
			tab:    132,
			name:   "播放器与同步",
			detail: "选择媒体来源，调整同步偏移。",
			tags:   "浏览器 媒体源 播放器 歌词延时 网易云 QQ音乐 Spotify",
			controls: []settingControl{
				{132, "PlayerResponseMode", "响应范围", "所有播放器 指定播放器 网易云 QQ音乐 Spotify player", "PlayerResponseMode", 0},
				{132, "BrowserMediaEnabled", "浏览器媒体", "浏览器 音频 网页播放 browser media", "BrowserMediaEnabled", 0},
				{132, "OffsetMilliseconds", "同步偏移", "歌词延时 时间偏移 offset ms", "OffsetMilliseconds", 0},
			},
		},
		{
			tab:    1,
			name:   "歌词与本地文件",
			detail: "设置翻译、逐字高亮、在线补全和本地歌词匹配。",
			tags:   "翻译 逐字 歌词路径 歌词柔光 LRC 本地歌词 在线补全",
			controls: []settingControl{
				{1, "MusicLyricGlow", "当前歌词柔光", "歌词 柔光 lyric glow", "MusicLyricGlow", 0},
				{1, "Translation", "显示翻译", "译文 歌词翻译 展开卡片翻译 translation", "Translation", 0},
				{1, "WordHighlight", "逐字高亮", "歌词进度涂色 逐字点亮 word highlight", "WordHighlight", 0},
				{1, "OnlineSongInfo", "在线歌曲补全", "在线补全 封面 歌名 歌词 online song info", "OnlineSongInfo", 0},
				{1, "LocalFolders", "本地歌词文件夹", "LRC 本地歌词 目录 路径 local folders", "LocalFolders", 0},
			},
		},
	}},
	{"通知与提醒", "volume_up", []settingSection{
		{
			tab:    2,
			name:   "应用通知",
			detail: "配置通知的接收、筛选与历史保留。",
			tags:   "微信 QQ 飞书 钉钉 企业微信 屏蔽 暂停 允许列表 清理 验证码 通知历史",
			controls: []settingControl{
				{2, "VerificationCodeEnabled", "验证码灵动岛", "短信 验证码 复制 verification code otp", "VerificationCodeEnabled", 0},
				{2, "NotificationsEnabled", "接收应用通知", "Windows 通知 横幅 notifications", "NotificationsEnabled", 0},
				{2, "PauseNotifications", "暂停通知", "免打扰 暂停 pause notifications", "PauseNotifications", 0},
				{2, "NotificationClickOpenApp", "点击通知打开应用", "点击 打开来源", "NotificationClickOpenApp", 0},
				{2, "NotificationWhitelistEnabled", "只接收允许列表", "白名单 允许列表 whitelist", "NotificationWhitelistEnabled", 0},
				{2, "NotificationBlacklistEnabled", "屏蔽指定应用", "黑名单 屏蔽列表 blacklist", "NotificationBlacklistEnabled", 0},
				{2, "NotificationAllowedApps", "通知允许列表", "白名单 编辑列表 allowed apps", "NotificationAllowedApps", 0},
				{2, "NotificationBlockedApps", "通知屏蔽列表", "黑名单 编辑列表 blocked apps", "NotificationBlockedApps", 0},
				{2, wechatHintsKey, "微信消息提醒", "微信 任务栏 闪烁 wechat", wechatHintsKey, 0},
				{2, "FeishuMessageHintsEnabled", "飞书消息提醒", "飞书 feishu", "FeishuMessageHintsEnabled", 0},
				{2, "DingTalkMessageHintsEnabled", "钉钉消息提醒", "钉钉 dingtalk", "DingTalkMessageHintsEnabled", 0},
				{2, "WeComMessageHintsEnabled", "企业微信消息提醒", "企业微信 wecom", "WeComMessageHintsEnabled", 0},
				{2, "ImAggregator.enabled", "6 源 IM 消息聚合", "微信 QQ Discord Telegram 钉钉 飞书 UIA 聚合 im aggregator", "ImAggregator.enabled", 0},
				{2, "ImAggregator.uiaBodyCapture", "UIA 正文提取", "UIA 正文 消息内容 uia body capture", "ImAggregator.uiaBodyCapture", 0},
				{2, "NotificationHistoryEnabled", "保留通知历史", "历史记录 notification history", "NotificationHistoryEnabled", 0},
				{2, "NotificationHistoryDays", "历史保留时间", "保留天数 history days", "NotificationHistoryDays", 0},
			},
		},
		{
			tab:    5,
			name:   "设备连接",
			detail: "设置耳机、手柄等设备的连接提醒。",
			tags:   "蓝牙 电量 键盘 鼠标 耳机 音响 手柄",
			controls: []settingControl{
				{5, "DeviceRemindersEnabled", "设备连接提醒", "蓝牙 外设 接入 移除 device reminders", "DeviceRemindersEnabled", 0},
				{5, "HeadphoneConnectionRemindersEnabled", "耳机连接", "蓝牙耳机 有线耳机 headphone", "HeadphoneConnectionRemindersEnabled", 0},
				{5, "SpeakerConnectionRemindersEnabled", "音响连接", "扬声器 音响 speaker", "SpeakerConnectionRemindersEnabled", 0},
				{5, "GamepadConnectionRemindersEnabled", "手柄连接", "XInput HID 手柄 gamepad", "GamepadConnectionRemindersEnabled", 0},
				{5, "MouseConnectionRemindersEnabled", "鼠标连接", "鼠标 mouse", "MouseConnectionRemindersEnabled", 0},
				{5, "KeyboardConnectionRemindersEnabled", "键盘连接", "键盘 keyboard", "KeyboardConnectionRemindersEnabled", 0},
				{5, "DeviceDisconnectRemindersEnabled", "设备断开", "移除 断开连接 disconnect", "DeviceDisconnectRemindersEnabled", 0},
			},
		},
		{
			tab:    6,
			name:   "提醒音效",
			detail: "为通知、计时和设备连接选择提示音。",
			tags:   "声音 音量 铃声 WAV 音色",
			controls: []settingControl{
				{6, "NotificationSound", "应用通知提示音", "通知 声音 音量 WAV notification sound", "NotificationSound", 0},
				{6, "TodoSound", "待办与计时提示音", "待办 计时 声音 音量 WAV todo sound", "TodoSound", 0},
				{6, "DeviceSound", "设备连接提示音", "设备 声音 音量 WAV device sound", "DeviceSound", 0},
			},
		},
		{
			tab:    7,
			name:   "按应用提醒",
			detail: "管理进入应用和使用时长规则。",
			tags:   "提醒规则 应用规则 限时 前台时长",
			controls: []settingControl{
				{7, "AppEntryRemindersEnabled", "进入应用时提醒", "应用规则 进入提醒 app entry", "AppEntryRemindersEnabled", 0},
				{7, "AppUsageRemindersEnabled", "前台使用时长提醒", "限时 累计时长 app usage", "AppUsageRemindersEnabled", 0},
			},
		},
	}},
	{"计时与待办", "timer", []settingSection{
		{
			tab:    8,
			name:   "计时、待办与剪贴板",
			detail: "设置锁屏暂停、到期提醒、待办默认颜色与剪贴板历史。",
			tags:   "专注 番茄钟 颜色 待办 锁屏 剪贴板 快捷键 隐私 置顶 历史",
			controls: []settingControl{
				{8, "TodoRemindersEnabled", "待办到期提醒", "待办 到期 提醒 todo reminder", "TodoRemindersEnabled", 0},
				{8, "TodoIslandEnabled", "待办灵动岛组件", "待办 清单 灵动岛 todo island", "TodoIslandEnabled", 0},
				{8, "FocusCountUp", "专注正向计时", "正向计时 专注 focus count up", "FocusCountUp", 0},
				{8, "FocusPauseOnLock", "锁屏暂停专注", "锁屏 暂停 专注 pause on lock", "FocusPauseOnLock", 0},
				{8, "TodoDefaultColor", "新待办默认颜色", "待办颜色 颜色 todo color", "TodoDefaultColor", 0},
				{8, "ClipboardEnabled", "启用剪贴板历史", "剪贴板 历史 文本 图片 文件 clipboard", "ClipboardEnabled", 0},
				{8, "ClipboardPaused", "暂停剪贴板捕获", "剪贴板 暂停 捕获 clipboard paused", "ClipboardPaused", 0},
				{8, "ClipboardAutoPaste", "回车或点选后自动粘贴", "剪贴板 自动粘贴 clipboard auto paste", "ClipboardAutoPaste", 0},
				{8, "ClipboardHotkey", "唤起快捷键", "剪贴板 快捷键 唤起 clipboard hotkey", "ClipboardHotkey", 0},
				{8, "ClipboardHistoryLimit", "历史记录上限", "剪贴板 历史 上限 条数 clipboard limit", "ClipboardHistoryLimit", 0},
				{8, "ClipboardExcludedApps", "隐私排除应用", "剪贴板 隐私 排除 应用 密码管理器 clipboard excluded", "ClipboardExcludedApps", 0},
			},
		},
	}},
	{"扩展管理", "puzzle", []settingSection{
		{
			tab:    tabExtensions,
			name:   "扩展管理",
			detail: "关闭后隐藏扩展入口并停止后台运行。",
			tags:   "插件 扩展 开关 extensions plugins",
			controls: []settingControl{
				{tabExtensions, "ext:quota", "AI 额度扩展", "AI 额度 配额 余额 quota", "ext:quota", PageQuota60},
				{tabExtensions, "ext:mail", "邮箱验证扩展", "邮箱验证 IMAP 验证码 mail", "ext:mail", PageMail60},
				{tabExtensions, "ext:hydration", "喝水提醒扩展", "喝水提醒 饮水 hydration", "ext:hydration", PageHydration60},
				{tabExtensions, "ext:sedentary", "久坐提醒扩展", "久坐提醒 起身 sedentary", "ext:sedentary", PageSedentary60},
				{tabExtensions, "ext:widgets", "小组件系统", "桌面组件 概览组件 小组件 widgets", "ext:widgets", PageWidgets},
			},
		},
	}},
	{"关于与更新", "download", []settingSection{
		{
			tab:    3,
			name:   "关于与更新",
			detail: "查看版本、更新说明，管理更新源与渠道，导出诊断包与反馈问题。",
			tags:   "检查更新 OTA 正式版 测试版 Gitee GitCode GitHub 版本 诊断 日志 错误 反馈 问题 文档 数据目录",
			controls: []settingControl{
				{3, "UpdateChannel", "更新渠道", "正式版 测试版 stable beta channel", "UpdateChannel", 0},
				{3, "UpdateSource", "更新源", "GitCode GitHub 镜像 update source", "UpdateSource", 0},
				{3, "AutoCheckUpdatesEnabled", "自动检查更新", "后台检查 OTA 自动更新 auto update", "AutoCheckUpdatesEnabled", 0},
				{3, "DiagnosticsSupport", "诊断与支持", "导出诊断包 日志 数据目录 反馈问题 文档 diagnostics logs", "DiagnosticsSupport", 0},
			},
		},
		{
			tab:    9,
			name:   "模块管理",
			detail: "查看内部 DLL 模块版本，单独替换或回滚模块。",
			tags:   "模块管理 DLL CORE 替换 回滚 刷新模块 module",
			controls: []settingControl{
				{9, "ModuleManager", "模块替换与回滚", "DLL CORE 刷新模块 安装并重启 取消暂存 module", "ModuleManager", 0},
			},
		},
	}},
}

// islandSearchCategory indexes Dynamic Island controls for Ctrl+K palette and
// settings search while keeping PageIsland60 as the sole top-level Island hub.
var islandSearchCategory = settingCategory{
	name: "灵动岛",
	icon: "island",
	sections: []settingSection{
		{
			tab:    tabIslandOverview,
			name:   "概览与模块",
			detail: "实时预览、常驻自由拼接长条、几何尺寸与上岛模块排序。",
			tags:   "灵动岛 预览 常驻长条 悬空距 圆角 双活 卫星岛 全屏 隐藏 上岛模块 排序 显示器",
			controls: []settingControl{
				{tabIslandOverview, "IslandTopGap", "顶部悬空距", "灵动岛 顶部间距 距离 top gap", "IslandTopGap", 0},
				{tabIslandOverview, "MotionRadius", "展开圆角", "灵动岛 圆角 半径 corner radius", "MotionRadius", 0},
				{tabIslandOverview, "IslandDualSatellite", "双活分离卫星岛", "双活 卫星岛 独立圆岛 satellite", "IslandDualSatellite", 0},
				{tabIslandOverview, "HideIslandWhenFullscreen", "全屏自动隐藏", "全屏 游戏 视频 自动隐藏 fullscreen", "HideIslandWhenFullscreen", 0},
				{tabIslandOverview, "IslandModuleOrder", "上岛模块与排序", "上岛模块 拖拽 排序 可见性 module order", "IslandModuleOrder", 0},
			},
		},
		{
			tab:    128,
			name:   "外观与材质",
			detail: "调整胶囊大小、字体、材质取色与音乐卡片排版。",
			tags:   "宽度 歌词 胶囊 字号 字体 排版 耀光玻璃 亚克力 莫奈 动态取色 透明度 颜色 磨砂 布局编辑器",
			controls: []settingControl{
				{128, "AutoCompactWidth", "随歌词调整灵动岛宽度", "自适应宽度 胶囊宽度 compact width", "AutoCompactWidth", 0},
				{128, "CompactWidth", "基础宽度", "胶囊宽度 固定宽度 compact width", "CompactWidth", 0},
				{128, "AutoCompactMaxWidth", "自适应宽度上限", "最大宽度 上限 max width", "AutoCompactMaxWidth", 0},
				{128, "FontSize", "歌词字号", "字号 字体大小 推荐字号 font size", "FontSize", 0},
				{128, "IslandFontFamily", "字体与作用范围", "灵动岛字体 控制中心字体 选择字体 font family", "IslandFontFamily", 0},
				{128, "TimerMonoDigits", "计时数字等宽", "等宽数字 番茄钟 倒计时 秒表 mono digits", "TimerMonoDigits", 0},
				{128, "CompactTranslation", "经典胶囊显示翻译", "收起 译文 翻译 compact translation", "CompactTranslation", 0},
				{128, "ChineseTwoLine", "中文双行", "双行歌词 下一句 two line", "ChineseTwoLine", 0},
				{128, "TranslationButton", "显示译按钮", "译文切换 语言按钮 translation button", "TranslationButton", 0},
				{129, "IslandColorSource", "灵动岛颜色来源", "专辑封面 系统强调色 自选主色 color source", "IslandColorSource", 0},
				{129, "IslandDynamicSeedColor", "灵动岛动态主色", "自选主色 种子色 seed color", "IslandDynamicSeedColor", 0},
				{129, "CoverBackground", "胶囊动态色彩", "胶囊 变色 cover background", "CoverBackground", 0},
				{129, "ExpandedMonetEnabled", "展开卡片动态色彩", "莫奈 卡片颜色 monet", "ExpandedMonetEnabled", 0},
				{129, "LyricColorFromCover", "歌词填色动态色彩", "歌词强调色 封面取色 lyric color", "LyricColorFromCover", 0},
				{129, "ExpandedCoverOverlay", "封面磨砂叠层", "玄墨水晶 氛围色场 cover overlay", "ExpandedCoverOverlay", 0},
				{129, "ClassicCapsuleMaterial", "经典胶囊材质", "耀光玻璃 亚克力 材质 capsule material", "ClassicCapsuleMaterial", 0},
				{129, "IslandMaterial", "展开卡片材质", "耀光玻璃 亚克力 材质 island material", "IslandMaterial", 0},
				{129, "PopupMaterial", "弹窗与提醒材质", "通知 系统提示 验证码 材质 popup material", "PopupMaterial", 0},
				{129, "IslandOpacity", "灵动岛整体透明度", "透明度 opacity", "IslandOpacity", 0},
				{135, "MusicLayoutEditor", "音乐卡片布局编辑器", "拖拽 排版 音乐卡片 layout editor", "MusicLayoutEditor", 0},
			},
		},
		{
			tab:    130,
			name:   "交互与常驻",
			detail: "调整悬停、拖动、手势和系统状态提示。",
			tags:   "托盘 位置 教程 滑动 游戏 手势 悬停 置顶 隐藏",
			controls: []settingControl{
				{130, "HideWhenPaused", "暂停音乐后隐藏", "暂停 隐藏 hide paused", "HideWhenPaused", 0},
				{130, "AlwaysOnTop", "始终置顶", "置顶 焦点 always on top", "AlwaysOnTop", 0},
				{130, "HoverExpand", "悬停展开", "鼠标悬停 展开 hover expand", "HoverExpand", 0},
				{130, "ClickAnywhereExpand", "点击任意区域展开", "点击 展开 click expand", "ClickAnywhereExpand", 0},
				{130, "SwipeActivities", "鼠标滚轮切换活动", "滚轮 切换 活动 swipe", "SwipeActivities", 0},
				{130, "HiddenDisplay", "隐藏后显示", "无显示 蓝条 hidden display", "HiddenDisplay", 0},
				{130, "EdgeHoverRevealEnabled", "鼠标触碰边缘显示", "触碰边缘 找回 edge hover", "EdgeHoverRevealEnabled", 0},
				{130, "Floating", "自由悬浮", "拖动 自由位置 floating", "Floating", 0},
				{130, "MusicClickOpenApp", "点击封面或歌名打开播放器", "封面 歌名 打开播放器", "MusicClickOpenApp", 0},
				{130, "SystemStateHintsEnabled", "系统状态提示", "大小写 数字锁定 麦克风 触控板 osd", "SystemStateHintsEnabled", 0},
				{130, "SystemStateHintPlacement", "系统状态提示位置", "灵动岛内 屏幕下方 placement", "SystemStateHintPlacement", 0},
			},
		},
		{
			tab:    131,
			name:   "动效与高级",
			detail: "调整光效、弹性手感预设与高级物理参数。",
			tags:   "动画 高光 过渡 光晕 弹簧 曲线 圆角",
			controls: []settingControl{
				{131, "MusicGlowEnabled", "音乐光晕", "呼吸 律动 外围光效 music glow", "MusicGlowEnabled", 0},
				{131, "TimerGlowEnabled", "计时运行光晕", "计时 光晕 timer glow", "TimerGlowEnabled", 0},
				{131, "UpdateGlowEnabled", "更新彩虹流光", "下载 校验 流光 update glow", "UpdateGlowEnabled", 0},
				{131, "MusicGlowMode", "音乐光晕方式", "柔和呼吸 音乐律动 glow mode", "MusicGlowMode", 0},
				{131, "MotionDuration", "动效时长", "动画时长 duration", "MotionDuration", 0},
				{131, "MotionCollapseDuration", "收起时长", "收起动画 collapse duration", "MotionCollapseDuration", 0},
				{131, "SpringMass", "弹簧质量", "物理 弹簧 mass", "SpringMass", 0},
				{131, "SpringStiffness", "弹簧刚度", "物理 弹簧 stiffness", "SpringStiffness", 0},
				{131, "SpringDamping", "弹簧阻尼", "物理 弹簧 damping", "SpringDamping", 0},
				{131, "CapsuleCornerRadius", "胶囊圆角", "圆角 胶囊 capsule radius", "CapsuleCornerRadius", 0},
			},
		},
	},
}

func allSearchableCategories() []settingCategory {
	all := make([]settingCategory, 0, len(settingsCategories)+1)
	all = append(all, settingsCategories...)
	all = append(all, islandSearchCategory)
	return all
}

func settingLocation(tab uint8) (int, settingSection) {
	for i, category := range settingsCategories {
		for _, section := range category.sections {
			if section.tab == tab {
				return i, section
			}
		}
	}
	return 0, settingsCategories[0].sections[0]
}

func settingGroupForTab(tab uint8) (int, settingCategory, settingSection) {
	for i, category := range settingsCategories {
		for _, section := range category.sections {
			if section.tab == tab {
				return i, category, section
			}
		}
	}
	for _, section := range islandSearchCategory.sections {
		if section.tab == tab {
			return -1, islandSearchCategory, section
		}
	}
	if tab >= TabIslandFirst && tab <= TabIslandLast {
		return -1, islandSearchCategory, settingSection{
			tab:    tab,
			name:   islandSearchCategory.sections[0].name,
			detail: islandSearchCategory.sections[0].detail,
		}
	}
	if tab == TabLayoutEditor {
		return -1, islandSearchCategory, settingSection{
			tab:    TabLayoutEditor,
			name:   "布局编辑器",
			detail: "拖拽与微调灵动岛展开态音乐元素布局。",
		}
	}
	return 0, settingsCategories[0], settingsCategories[0].sections[0]
}

func (a *App) moduleManagementEnabled() bool {
	if a == nil || a.State == nil {
		return false
	}
	caps, ok := a.State["capabilities"].(map[string]any)
	if !ok {
		return false
	}
	enabled, _ := caps["moduleManagement"].(bool)
	return enabled
}

func (a *App) sectionAllowed(sec settingSection) bool {
	if sec.tab == 9 {
		return a != nil && a.moduleManagementEnabled()
	}
	return true
}

func (a *App) visibleSections(sections []settingSection) []settingSection {
	out := make([]settingSection, 0, len(sections))
	for _, sec := range sections {
		if a.sectionAllowed(sec) {
			out = append(out, sec)
		}
	}
	return out
}

func (a *App) controlAllowed(ctrl settingControl) bool {
	if ctrl.tab == 9 && (a == nil || !a.moduleManagementEnabled()) {
		return false
	}
	if ctrl.extPage != 0 && a != nil && !a.extensionEnabled(ctrl.extPage) {
		return false
	}
	return true
}

func controlMatchesQuery(category settingCategory, section settingSection, ctrl settingControl, query string) bool {
	haystack := ctrl.label + " " + i18n.Tr(ctrl.label) + " " + ctrl.key + " " + ctrl.keywords + " " +
		section.name + " " + i18n.Tr(section.name) + " " + category.name + " " + i18n.Tr(category.name)
	return containsFold(haystack, query)
}

func sectionMatchesQuery(category settingCategory, section settingSection, query string) bool {
	haystack := category.name + " " + i18n.Tr(category.name) + " " + section.name + " " + i18n.Tr(section.name) + " " +
		section.detail + " " + i18n.Tr(section.detail) + " " + section.tags
	return containsFold(haystack, query)
}

func searchSettings(query string, matches []uint8) []uint8 {
	query = strings.TrimSpace(query)
	for _, category := range settingsCategories {
		for _, section := range category.sections {
			if section.tab == 9 {
				continue
			}
			matched := sectionMatchesQuery(category, section, query)
			if !matched {
				for _, ctrl := range section.controls {
					if ctrl.extPage != 0 || ctrl.tab == 9 {
						continue
					}
					if controlMatchesQuery(category, section, ctrl, query) {
						matched = true
						break
					}
				}
			}
			if matched && !slices.Contains(matches, section.tab) {
				matches = append(matches, section.tab)
			}
		}
	}
	return matches
}

func (a *App) searchSettings(query string, matches []uint8) []uint8 {
	query = strings.TrimSpace(query)
	for _, category := range settingsCategories {
		for _, section := range category.sections {
			if !a.sectionAllowed(section) {
				continue
			}
			matched := sectionMatchesQuery(category, section, query)
			if !matched {
				for _, ctrl := range section.controls {
					if !a.controlAllowed(ctrl) {
						continue
					}
					if controlMatchesQuery(category, section, ctrl, query) {
						matched = true
						break
					}
				}
			}
			if matched && !slices.Contains(matches, section.tab) {
				matches = append(matches, section.tab)
			}
		}
	}
	return matches
}

func (a *App) searchSettingsItems(query string) []settingsSearchItem {
	query = strings.TrimSpace(query)
	if query == "" {
		return nil
	}
	var items []settingsSearchItem
	for _, category := range allSearchableCategories() {
		for _, section := range category.sections {
			if !a.sectionAllowed(section) {
				continue
			}
			if sectionMatchesQuery(category, section, query) {
				items = append(items, settingsSearchItem{
					tab:      section.tab,
					title:    section.name,
					subtitle: category.name,
					icon:     category.icon,
				})
			}
		}
	}
	for _, category := range allSearchableCategories() {
		for _, section := range category.sections {
			if !a.sectionAllowed(section) {
				continue
			}
			for _, ctrl := range section.controls {
				if !a.controlAllowed(ctrl) {
					continue
				}
				if controlMatchesQuery(category, section, ctrl, query) {
					items = append(items, settingsSearchItem{
						tab:      ctrl.tab,
						title:    ctrl.label,
						subtitle: category.name + " · " + section.name,
						icon:     category.icon,
						targetID: ctrl.targetID,
					})
				}
			}
		}
	}
	return items
}

func (a *App) searchPaletteMatches(query string) []paletteMatch {
	query = strings.TrimSpace(query)
	var matches []paletteMatch
	for _, route := range pages60Routes {
		if !a.extensionEnabled(route.page) {
			continue
		}
		haystack := route.name + " " + route.detail + " " + route.keywords
		if query == "" || containsFold(haystack, query) {
			matches = append(matches, paletteMatch{
				kind:     paletteMatchPage,
				page:     route.page,
				title:    route.name,
				subtitle: "页面",
				icon:     route.icon,
			})
		}
	}
	if query == "" {
		for _, category := range settingsCategories {
			first := category.sections[0]
			matches = append(matches, paletteMatch{
				kind:     paletteMatchSection,
				tab:      first.tab,
				title:    category.name,
				subtitle: "系统设置",
				icon:     category.icon,
			})
		}
		return matches
	}
	for _, category := range allSearchableCategories() {
		for _, section := range category.sections {
			if !a.sectionAllowed(section) {
				continue
			}
			if sectionMatchesQuery(category, section, query) {
				matches = append(matches, paletteMatch{
					kind:     paletteMatchSection,
					tab:      section.tab,
					title:    section.name,
					subtitle: "设置 · " + category.name,
					icon:     category.icon,
				})
			}
		}
	}
	for _, category := range allSearchableCategories() {
		for _, section := range category.sections {
			if !a.sectionAllowed(section) {
				continue
			}
			for _, ctrl := range section.controls {
				if !a.controlAllowed(ctrl) {
					continue
				}
				if controlMatchesQuery(category, section, ctrl, query) {
					matches = append(matches, paletteMatch{
						kind:     paletteMatchControl,
						tab:      ctrl.tab,
						title:    ctrl.label,
						subtitle: category.name + " · " + section.name,
						icon:     category.icon,
						targetID: ctrl.targetID,
					})
				}
			}
		}
	}
	return matches
}
