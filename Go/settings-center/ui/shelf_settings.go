package ui

import (
	"fmt"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
)

const tabShelfClipboardInbox uint8 = 11

func (a *App) shelfSnapshotMap() map[string]any {
	if a.State == nil {
		return nil
	}
	m, _ := a.State["fileShelf"].(map[string]any)
	return m
}

func (a *App) clipboardSnapshotMap() map[string]any {
	if a.State == nil {
		return nil
	}
	m, _ := a.State["clipboardHistory"].(map[string]any)
	return m
}

func (a *App) inboxSnapshotMap() map[string]any {
	if a.State == nil {
		return nil
	}
	m, _ := a.State["notificationInbox"].(map[string]any)
	return m
}

func mapIntField(m map[string]any, key string) int {
	if m == nil {
		return 0
	}
	if f, ok := m[key].(float64); ok {
		return int(f)
	}
	return 0
}

// shelfClipboardInboxSettings 在 COUI 17 独立一级分类「效率工具」中渲染文件暂存架、剪贴板历史与通知收件箱设置。
func (a *App) shelfClipboardInboxSettings(p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	canAct := a.Connected || a.onCommand != nil
	cursor := y

	// ---- 1. 文件暂存架 ----
	shelfSnap := a.shelfSnapshotMap()
	shelfCount := mapIntField(shelfSnap, "count")
	shelfErr := stateString(shelfSnap, "", "error")
	shelfEnabled := a.leafBool("FileShelfEnabled", true)
	shelfMax := int(a.leafFloat("FileShelfMaxItems", 24))

	cursor = couiCategory60(&t, "文件暂存架（拖拽中转）", x, cursor, w)
	shelfH := float32(196)
	if shelfErr != "" {
		shelfH += 24
	}
	card60(&t, x, cursor, w, shelfH, themes.RadiusCard60)

	label60("启用文件暂存架", x+20, cursor+16, 14, t.text, 600, w-120).Style(s.Overflow(s.Clip))
	label60("支持将本地文件拖入灵动岛暂存，仅保存路径引用并拦截可执行文件直接运行", x+20, cursor+38, 12, t.secondary, 400, w-120).Style(s.Overflow(s.Clip))
	// TODO(mygo 1.0): c.Key is gone: give an element its key with .Key(k), and keyed rows with ui.For
	toggle60(&t, x+w-62, cursor+22, shelfEnabled, func() {
		a.pushNative("FileShelfEnabled", !shelfEnabled)
	}).Disabled(!canAct).Label("启用文件暂存架开关")

	rowY := cursor + 68
	rule60(&t, x+20, rowY, w-40)
	label60(fmt.Sprintf("最大暂存数量（当前 %d 个文件）", shelfCount), x+20, rowY+12, 13, t.text, 500, w-160).Style(s.Overflow(s.Clip))
	shelfOpts := []int{12, 24, 50, 100}
	shelfLabels := []string{"12 个", "24 个", "50 个", "100 个"}
	shelfSel := 1
	for i, v := range shelfOpts {
		if shelfMax == v {
			shelfSel = i
			break
		}
	}
	segmented60(&t, shelfLabels, x+20, rowY+38, w-40, 32, shelfSel, func(idx int) {
		if !canAct || idx < 0 || idx >= len(shelfOpts) {
			return
		}
		a.pushNative("FileShelfMaxItems", shelfOpts[idx])
	})

	rowY += 80
	rule60(&t, x+20, rowY, w-40)
	Button60(&t, "清空文件暂存架", x+w-128, rowY+10, 108, 30, "清空暂存架", "delete", 1, canAct && shelfCount > 0, func() {
		a.command("shelfClear", map[string]any{})
	}).Label("清空文件暂存架").Style(s.Radius(15))
	if shelfErr != "" {
		label60(shelfErr, x+20, rowY+46, 11.5, t.red, 500, w-40).Style(s.Overflow(s.Clip))
	}
	cursor += shelfH + 18

	// ---- 2. 剪贴板历史 ----
	clipSnap := a.clipboardSnapshotMap()
	clipCount := mapIntField(clipSnap, "count")
	clipSkipped := mapIntField(clipSnap, "privacySkipped")
	clipErr := stateString(clipSnap, "", "error")
	clipEnabled := a.leafBool("ClipboardHistoryEnabled", false)
	clipExclude := a.leafBool("ClipboardExcludeSensitive", true)
	clipMax := int(a.leafFloat("ClipboardMaxItems", 50))
	clipMaxBytes := int(a.leafFloat("ClipboardMaxItemBytes", 65536))

	cursor = couiCategory60(&t, "剪贴板历史（隐私优先 · 默认关闭）", x, cursor, w)
	clipH := float32(316)
	if clipErr != "" {
		clipH += 24
	}
	card60(&t, x, cursor, w, clipH, themes.RadiusCard60)

	label60("启用剪贴板历史", x+20, cursor+16, 14, t.text, 600, w-120).Style(s.Overflow(s.Clip))
	label60(fmt.Sprintf("默认关闭；已记录 %d 条，已拦截 %d 条敏感/密码管理器内容", clipCount, clipSkipped), x+20, cursor+38, 12, t.secondary, 400, w-120).Style(s.Overflow(s.Clip))
	toggle60(&t, x+w-62, cursor+22, clipEnabled, func() {
		a.pushNative("ClipboardHistoryEnabled", !clipEnabled)
	}).Disabled(!canAct).Label("启用剪贴板历史开关")

	rowY = cursor + 68
	rule60(&t, x+20, rowY, w-40)
	label60("跳过密码管理器与验证码内容", x+20, rowY+12, 13.5, t.text, 600, w-120).Style(s.Overflow(s.Clip))
	label60("识别 Windows 剪贴板隐私标记并自动忽略一次性验证码（fail-closed）", x+20, rowY+32, 12, t.secondary, 400, w-120).Style(s.Overflow(s.Clip))
	toggle60(&t, x+w-62, rowY+16, clipExclude, func() {
		a.pushNative("ClipboardExcludeSensitive", !clipExclude)
	}).Disabled(!canAct).Label("跳过敏感剪贴板内容开关")

	rowY += 60
	rule60(&t, x+20, rowY, w-40)
	label60("历史保留条数上限", x+20, rowY+10, 13, t.text, 500, w-40).Style(s.Overflow(s.Clip))
	clipOpts := []int{20, 50, 100, 200}
	clipLabels := []string{"20 条", "50 条", "100 条", "200 条"}
	clipSel := 1
	for i, v := range clipOpts {
		if clipMax == v {
			clipSel = i
			break
		}
	}
	segmented60(&t, clipLabels, x+20, rowY+34, w-40, 30, clipSel, func(idx int) {
		if !canAct || idx < 0 || idx >= len(clipOpts) {
			return
		}
		a.pushNative("ClipboardMaxItems", clipOpts[idx])
	})

	rowY += 72
	rule60(&t, x+20, rowY, w-40)
	label60("单条文本大小上限", x+20, rowY+10, 13, t.text, 500, w-40).Style(s.Overflow(s.Clip))
	sizeOpts := []int{16384, 65536, 131072, 262144}
	sizeLabels := []string{"16 KB", "64 KB", "128 KB", "256 KB"}
	sizeSel := 1
	for i, v := range sizeOpts {
		if clipMaxBytes == v {
			sizeSel = i
			break
		}
	}
	segmented60(&t, sizeLabels, x+20, rowY+34, w-40, 30, sizeSel, func(idx int) {
		if !canAct || idx < 0 || idx >= len(sizeOpts) {
			return
		}
		a.pushNative("ClipboardMaxItemBytes", sizeOpts[idx])
	})

	rowY += 72
	rule60(&t, x+20, rowY, w-40)
	Button60(&t, "清空非置顶剪贴板历史", x+w-136, rowY+8, 116, 30, "清空历史", "delete", 1, canAct && clipCount > 0, func() {
		a.command("clipboardClear", map[string]any{"includePinned": false})
	}).Label("清空非置顶剪贴板历史").Style(s.Radius(15))
	if clipErr != "" {
		label60(clipErr, x+20, rowY+44, 11.5, t.red, 500, w-40).Style(s.Overflow(s.Clip))
	}
	cursor += clipH + 18

	// ---- 3. 通知收件箱 ----
	inboxSnap := a.inboxSnapshotMap()
	inboxCount := mapIntField(inboxSnap, "count")
	inboxUnread := mapIntField(inboxSnap, "unreadCount")
	inboxErr := stateString(inboxSnap, "", "error")
	inboxEnabled := a.leafBool("NotificationInboxEnabled", true)
	inboxMax := int(a.leafFloat("NotificationInboxMaxItems", 80))

	cursor = couiCategory60(&t, "通知收件箱", x, cursor, w)
	inboxH := float32(198)
	if inboxErr != "" {
		inboxH += 24
	}
	card60(&t, x, cursor, w, inboxH, themes.RadiusCard60)

	label60("启用通知收件箱卡片", x+20, cursor+16, 14, t.text, 600, w-120).Style(s.Overflow(s.Clip))
	label60(fmt.Sprintf("汇总系统通知与验证码快捷动作（共 %d 条，未读 %d 条）", inboxCount, inboxUnread), x+20, cursor+38, 12, t.secondary, 400, w-120).Style(s.Overflow(s.Clip))
	toggle60(&t, x+w-62, cursor+22, inboxEnabled, func() {
		a.pushNative("NotificationInboxEnabled", !inboxEnabled)
	}).Disabled(!canAct).Label("启用通知收件箱开关")

	rowY = cursor + 68
	rule60(&t, x+20, rowY, w-40)
	label60("收件箱最大保留条数", x+20, rowY+12, 13, t.text, 500, w-40).Style(s.Overflow(s.Clip))
	inboxOpts := []int{40, 80, 120, 200}
	inboxLabels := []string{"40 条", "80 条", "120 条", "200 条"}
	inboxSel := 1
	for i, v := range inboxOpts {
		if inboxMax == v {
			inboxSel = i
			break
		}
	}
	segmented60(&t, inboxLabels, x+20, rowY+38, w-40, 32, inboxSel, func(idx int) {
		if !canAct || idx < 0 || idx >= len(inboxOpts) {
			return
		}
		a.pushNative("NotificationInboxMaxItems", inboxOpts[idx])
	})

	rowY += 80
	rule60(&t, x+20, rowY, w-40)
	Button60(&t, "收件箱全部已读", x+w-328, rowY+10, 96, 30, "全部已读", "", 1, canAct && inboxUnread > 0, func() {
		a.command("inboxMarkAllRead", map[string]any{})
	}).Label("收件箱全部已读").Style(s.Radius(15))
	Button60(&t, "刷新通知收件箱", x+w-224, rowY+10, 96, 30, "刷新状态", "", 1, canAct, func() {
		a.command("inboxRefresh", map[string]any{})
	}).Label("刷新通知收件箱").Style(s.Radius(15))
	Button60(&t, "清空通知收件箱", x+w-120, rowY+10, 100, 30, "清空收件箱", "delete", 1, canAct && inboxCount > 0, func() {
		a.command("inboxClear", map[string]any{})
	}).Label("清空通知收件箱").Style(s.Radius(15))
	if inboxErr != "" {
		label60(inboxErr, x+20, rowY+46, 11.5, t.red, 500, w-40).Style(s.Overflow(s.Clip))
	}

	return cursor + inboxH + 16
}
