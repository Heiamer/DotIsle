package ui

import "dotisle/settings/i18n"

// tr 使用当前活动界面语言查询强类型双语词典。
func tr(key i18n.Key) string {
	return i18n.T(key)
}

// trf 使用当前活动界面语言查询并执行命名占位符替换。
func trf(key i18n.Key, args ...i18n.Arg) string {
	return i18n.F(key, args...)
}

// locale 读取当前控制中心配置中的 Language 字段并归一化为受支持的双语枚举。
func (a *App) locale() i18n.Locale {
	return i18n.NormalizeLocale(a.leafString("Language", string(i18n.LocaleZhCN)))
}

// syncLocale 将配置中的 Language 同步至当前进程活动语言状态（每帧渲染前调用）。
func (a *App) syncLocale() i18n.Locale {
	loc := a.locale()
	i18n.SetActiveLocale(loc)
	return loc
}

// setLanguage 切换界面语言：立即刷新控制中心本地状态并通过 Named Pipe 同步至 C++ island-core。
func (a *App) setLanguage(lang string) {
	loc := i18n.NormalizeLocale(lang)
	if a.settings() != nil {
		a.settings()["Language"] = string(loc)
	}
	i18n.SetActiveLocale(loc)
	a.pushNative("Language", string(loc))
	a.Refresh()
}
