package ui

import (
	"fmt"

	"dotisle/settings/prefs"

	"github.com/egoist/mygo/ui"
)

const tabShelfClipboardInbox uint8 = 11

func (a *App) prefBoolDefault(key string, fallback bool) bool {
	if v, ok := a.pref(key).(bool); ok {
		return v
	}
	return fallback
}

func (a *App) prefIntDefault(key string, fallback int) int {
	switch v := a.pref(key).(type) {
	case float64:
		return int(v)
	case int:
		return v
	}
	return fallback
}

func (a *App) stateCount(section, field string) int {
	if a.State == nil {
		return 0
	}
	sub, ok := a.State[section].(map[string]any)
	if !ok {
		return 0
	}
	if n, ok := sub[field].(float64); ok {
		return int(n)
	}
	if n, ok := sub[field].(int); ok {
		return n
	}
	return 0
}

func (a *App) shelfClipboardInboxSettings(c *ui.Context, p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	curY := y

	// 1. 文件暂存架配置卡片
	shelfEnabled := a.prefBoolDefault("FileShelfEnabled", true)
	shelfMax := a.prefIntDefault("FileShelfMaxItems", prefs.FileShelfDefaultMaxItems)
	shelfCount := a.stateCount("fileShelf", "count")
	shelfErr := stateString(a.State, "", "fileShelf", "error")

	shelfH := float32(186)
	if shelfErr != "" {
		shelfH += 24
	}
	settingCard(c, x, curY, w, shelfH, t.surface)
	settingToggleRow(c, p, "启用文件暂存架", "文件暂存架（OLE 拖拽）",
		fmt.Sprintf("当前已暂存 %d 项 · 支持拖入/拖出并自动拦截 UNC 与危险脚本", shelfCount),
		x+18, curY+4, w-36, shelfEnabled, func() {
			a.pushNative("FileShelfEnabled", !shelfEnabled)
		})
	settingSeparator(c, p, x+18, curY+64, w-36)
	label60(c, "最大暂存文件数", x+18, curY+76, 13, t.text, 500, 140)
	shelfPresets := []int{12, 24, 50, 100}
	shelfLabels := []string{"12 项", "24 项", "50 项", "100 项"}
	shelfSel := -1
	for i, v := range shelfPresets {
		if v == shelfMax {
			shelfSel = i
		}
	}
	chipSelectRow60(c, &t, "shelf-max", shelfLabels, shelfSel, x+18, curY+100, w-156, 30, 8, func(idx int) {
		a.pushNative("FileShelfMaxItems", shelfPresets[idx])
	})
	Button60(c, &t, "清空文件暂存架", x+w-128, curY+100, 110, 30, "清空暂存架", "delete", 1, shelfCount > 0, func() {
		a.command("shelfClear", nil)
	})
	label60(c, "仅接受本地绝对路径，禁止直接执行 .exe / .bat / .ps1 等可执行或脚本文件。", x+18, curY+144, 12, t.secondary, 400, w-36)
	if shelfErr != "" {
		label60(c, shelfErr, x+18, curY+168, 12, p.Scheme.Error, 500, w-36)
	}
	curY += shelfH + 14

	// 2. 剪贴板历史配置卡片
	clipEnabled := a.prefBoolDefault("ClipboardHistoryEnabled", true)
	clipExclude := a.prefBoolDefault("ClipboardExcludeSensitive", true)
	clipMax := a.prefIntDefault("ClipboardMaxItems", prefs.ClipboardDefaultMaxItems)
	clipBytes := a.prefIntDefault("ClipboardMaxItemBytes", prefs.ClipboardDefaultItemBytes)
	clipCount := a.stateCount("clipboardHistory", "count")
	clipSkipped := a.stateCount("clipboardHistory", "privacySkipped")
	clipErr := stateString(a.State, "", "clipboardHistory", "error")

	clipH := float32(286)
	if clipErr != "" {
		clipH += 24
	}
	settingCard(c, x, curY, w, clipH, t.surface)
	settingToggleRow(c, p, "启用剪贴板历史", "剪贴板历史",
		fmt.Sprintf("当前保留 %d 条 · 已拦截敏感记录 %d 次", clipCount, clipSkipped),
		x+18, curY+4, w-36, clipEnabled, func() {
			a.pushNative("ClipboardHistoryEnabled", !clipEnabled)
		})
	settingSeparator(c, p, x+18, curY+64, w-36)
	settingToggleRow(c, p, "排除隐私与密码管理器内容", "隐私与密码管理器保护",
		"自动识别并跳过 ExcludeClipboardContentFromMonitorProcessing 与密码管理器隐私格式",
		x+18, curY+66, w-36, clipExclude, func() {
			a.pushNative("ClipboardExcludeSensitive", !clipExclude)
		})
	settingSeparator(c, p, x+18, curY+128, w-36)
	label60(c, "最大保留条数", x+18, curY+140, 13, t.text, 500, 140)
	clipPresets := []int{20, 50, 100, 200}
	clipLabels := []string{"20 条", "50 条", "100 条", "200 条"}
	clipSel := -1
	for i, v := range clipPresets {
		if v == clipMax {
			clipSel = i
		}
	}
	chipSelectRow60(c, &t, "clip-max", clipLabels, clipSel, x+18, curY+164, w-156, 30, 8, func(idx int) {
		a.pushNative("ClipboardMaxItems", clipPresets[idx])
	})
	Button60(c, &t, "清空剪贴板历史", x+w-128, curY+164, 110, 30, "清空历史", "delete", 1, clipCount > 0, func() {
		a.command("clipboardClear", map[string]any{"includePinned": false})
	})
	label60(c, "单条文本大小上限", x+18, curY+208, 13, t.text, 500, 160)
	bytePresets := []int{16384, 65536, 131072, 262144}
	byteLabels := []string{"16 KiB", "64 KiB", "128 KiB", "256 KiB"}
	byteSel := -1
	for i, v := range bytePresets {
		if v == clipBytes {
			byteSel = i
		}
	}
	chipSelectRow60(c, &t, "clip-bytes", byteLabels, byteSel, x+18, curY+232, w-36, 30, 8, func(idx int) {
		a.pushNative("ClipboardMaxItemBytes", bytePresets[idx])
	})
	if clipErr != "" {
		label60(c, clipErr, x+18, curY+270, 12, p.Scheme.Error, 500, w-36)
	}
	curY += clipH + 14

	// 3. 通知收件箱配置卡片
	inboxEnabled := a.prefBoolDefault("NotificationInboxEnabled", true)
	inboxMax := a.prefIntDefault("NotificationInboxMaxItems", prefs.InboxDefaultMaxItems)
	inboxCount := a.stateCount("notificationInbox", "count")
	inboxUnread := a.stateCount("notificationInbox", "unreadCount")
	inboxMsg := stateString(a.State, "连接灵动岛后显示 Windows 通知权限状态", "notificationInbox", "message")
	inboxErr := stateString(a.State, "", "notificationInbox", "error")

	inboxH := float32(198)
	if inboxErr != "" {
		inboxH += 24
	}
	settingCard(c, x, curY, w, inboxH, t.surface)
	settingToggleRow(c, p, "启用通知收件箱", "通知收件箱",
		fmt.Sprintf("共 %d 条（%d 条未读）· %s", inboxCount, inboxUnread, inboxMsg),
		x+18, curY+4, w-36, inboxEnabled, func() {
			a.pushNative("NotificationInboxEnabled", !inboxEnabled)
		})
	settingSeparator(c, p, x+18, curY+64, w-36)
	label60(c, "收件箱最大保留条数", x+18, curY+76, 13, t.text, 500, 160)
	inboxPresets := []int{30, 80, 120, 200}
	inboxLabels := []string{"30 条", "80 条", "120 条", "200 条"}
	inboxSel := -1
	for i, v := range inboxPresets {
		if v == inboxMax {
			inboxSel = i
		}
	}
	chipSelectRow60(c, &t, "inbox-max", inboxLabels, inboxSel, x+18, curY+100, w-36, 30, 8, func(idx int) {
		a.pushNative("NotificationInboxMaxItems", inboxPresets[idx])
	})
	Button60(c, &t, "收件箱全部已读", x+18, curY+144, 118, 30, "全部标为已读", "", 1, inboxUnread > 0, func() {
		a.command("inboxMarkAllRead", nil)
	})
	Button60(c, &t, "刷新通知收件箱", x+146, curY+144, 108, 30, "刷新状态", "", 1, true, func() {
		a.command("inboxRefresh", nil)
	})
	Button60(c, &t, "清空通知收件箱", x+w-128, curY+144, 110, 30, "清空收件箱", "delete", 1, inboxCount > 0, func() {
		a.command("inboxClear", nil)
	})
	if inboxErr != "" {
		label60(c, inboxErr, x+18, curY+182, 12, p.Scheme.Error, 500, w-36)
	}
	return curY + inboxH
}
