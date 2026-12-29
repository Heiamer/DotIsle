package ui

import (
	"dotisle/settings/i18n"
	"fmt"

	"dotisle/settings/themes"
	"dotisle/settings/ui/core"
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

	cursor = couiCategory60(&t, tr(i18n.KeyUiShelfSettings38cc9500), x, cursor, w)
	shelfDesc := tr(i18n.KeyUiShelfSettingsC9991cf7)
	shelfDescH := core.WrappedTextHeight(shelfDesc, w-120, 12, LineHeight(12))
	shelfHeadH := max(float32(68), 38+shelfDescH+12)
	shelfErrH := float32(0)
	if shelfErr != "" {
		shelfErrH = core.WrappedTextHeight(shelfErr, w-40, 11.5, LineHeight(11.5)) + 10
	}
	shelfH := shelfHeadH + 80 + 48 + shelfErrH
	card60(&t, x, cursor, w, shelfH, themes.RadiusCard60)

	label60(tr(i18n.KeyUiShelfSettings0287c1bd), x+20, cursor+16, 14, t.text, 600, w-120)
	wrappedLabel60(shelfDesc, x+20, cursor+38, 12, t.secondary, 400, w-120)
	toggle60(&t, x+w-62, cursor+22, shelfEnabled, func() {
		a.pushNative("FileShelfEnabled", !shelfEnabled)
	}).Disabled(!canAct).Label(tr(i18n.KeyUiShelfSettings78d1affd))

	rowY := cursor + shelfHeadH
	rule60(&t, x+20, rowY, w-40)
	label60(fmt.Sprintf(tr(i18n.KeyUiShelfSettings32953b60), shelfCount), x+20, rowY+12, 13, t.text, 500, w-160)
	shelfOpts := []int{12, 24, 50, 100}
	shelfLabels := []string{tr(i18n.KeyUiShelfSettings7cd2ee13), tr(i18n.KeyUiShelfSettingsE6d1c470), tr(i18n.KeyUiShelfSettings7a5c4a3a), tr(i18n.KeyUiShelfSettings058698d7)}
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
	Button60(&t, tr(i18n.KeyUiShelfSettings77a7296f), x+w-128, rowY+10, 108, 30, tr(i18n.KeyUiShelfSettingsF0a9afc1), "delete", 1, canAct && shelfCount > 0, func() {
		a.command("shelfClear", map[string]any{})
	}).Label(tr(i18n.KeyUiShelfSettings77a7296f)).Style(s.Radius(15))
	if shelfErr != "" {
		wrappedLabel60(shelfErr, x+20, rowY+46, 11.5, t.red, 500, w-40)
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

	cursor = couiCategory60(&t, tr(i18n.KeyUiShelfSettings40a35bb2), x, cursor, w)
	clipDesc1 := fmt.Sprintf(tr(i18n.KeyUiShelfSettings3308e5e5), clipCount, clipSkipped)
	clipDesc2 := tr(i18n.KeyUiShelfSettings1dbb8304)
	clipHeadH := max(float32(68), 38+core.WrappedTextHeight(clipDesc1, w-120, 12, LineHeight(12))+12)
	clipSensH := max(float32(60), 32+core.WrappedTextHeight(clipDesc2, w-120, 12, LineHeight(12))+12)
	clipErrH := float32(0)
	if clipErr != "" {
		clipErrH = core.WrappedTextHeight(clipErr, w-40, 11.5, LineHeight(11.5)) + 10
	}
	clipH := clipHeadH + clipSensH + 72 + 72 + 46 + clipErrH
	card60(&t, x, cursor, w, clipH, themes.RadiusCard60)

	label60(tr(i18n.KeyUiShelfSettings781b8c4c), x+20, cursor+16, 14, t.text, 600, w-120)
	wrappedLabel60(clipDesc1, x+20, cursor+38, 12, t.secondary, 400, w-120)
	toggle60(&t, x+w-62, cursor+22, clipEnabled, func() {
		a.pushNative("ClipboardHistoryEnabled", !clipEnabled)
	}).Disabled(!canAct).Label(tr(i18n.KeyUiShelfSettings80ce92ea))

	rowY = cursor + clipHeadH
	rule60(&t, x+20, rowY, w-40)
	label60(tr(i18n.KeyUiShelfSettings38a1155b), x+20, rowY+12, 13.5, t.text, 600, w-120)
	wrappedLabel60(clipDesc2, x+20, rowY+32, 12, t.secondary, 400, w-120)
	toggle60(&t, x+w-62, rowY+16, clipExclude, func() {
		a.pushNative("ClipboardExcludeSensitive", !clipExclude)
	}).Disabled(!canAct).Label(tr(i18n.KeyUiShelfSettingsAc78ff25))

	rowY += clipSensH
	rule60(&t, x+20, rowY, w-40)
	label60(tr(i18n.KeyUiShelfSettingsDaadcf88), x+20, rowY+10, 13, t.text, 500, w-40)
	clipOpts := []int{20, 50, 100, 200}
	clipLabels := []string{tr(i18n.KeyUiShelfSettings02ca52cc), tr(i18n.KeyUiShelfSettingsB5ff0dec), tr(i18n.KeyUiShelfSettingsF38883d2), tr(i18n.KeyUiShelfSettings2f00b491)}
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
	label60(tr(i18n.KeyUiShelfSettings9a5cda6f), x+20, rowY+10, 13, t.text, 500, w-40)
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
	Button60(&t, tr(i18n.KeyUiShelfSettings9cfb33b1), x+w-136, rowY+8, 116, 30, tr(i18n.KeyUiShelfSettings578bbcfa), "delete", 1, canAct && clipCount > 0, func() {
		a.command("clipboardClear", map[string]any{"includePinned": false})
	}).Label(tr(i18n.KeyUiShelfSettings9cfb33b1)).Style(s.Radius(15))
	if clipErr != "" {
		wrappedLabel60(clipErr, x+20, rowY+44, 11.5, t.red, 500, w-40)
	}
	cursor += clipH + 18

	// ---- 3. 通知收件箱 ----
	inboxSnap := a.inboxSnapshotMap()
	inboxCount := mapIntField(inboxSnap, "count")
	inboxUnread := mapIntField(inboxSnap, "unreadCount")
	inboxErr := stateString(inboxSnap, "", "error")
	inboxEnabled := a.leafBool("NotificationInboxEnabled", true)
	inboxMax := int(a.leafFloat("NotificationInboxMaxItems", 80))

	cursor = couiCategory60(&t, tr(i18n.KeyUiShelfSettings7f0d5ec2), x, cursor, w)
	inboxDesc := fmt.Sprintf(tr(i18n.KeyUiShelfSettings040b21ab), inboxCount, inboxUnread)
	inboxHeadH := max(float32(68), 38+core.WrappedTextHeight(inboxDesc, w-120, 12, LineHeight(12))+12)
	inboxErrH := float32(0)
	if inboxErr != "" {
		inboxErrH = core.WrappedTextHeight(inboxErr, w-40, 11.5, LineHeight(11.5)) + 10
	}
	inboxH := inboxHeadH + 80 + 50 + inboxErrH
	card60(&t, x, cursor, w, inboxH, themes.RadiusCard60)

	label60(tr(i18n.KeyUiShelfSettings01a1f9e5), x+20, cursor+16, 14, t.text, 600, w-120)
	wrappedLabel60(inboxDesc, x+20, cursor+38, 12, t.secondary, 400, w-120)
	toggle60(&t, x+w-62, cursor+22, inboxEnabled, func() {
		a.pushNative("NotificationInboxEnabled", !inboxEnabled)
	}).Disabled(!canAct).Label(tr(i18n.KeyUiShelfSettingsFc25991a))

	rowY = cursor + inboxHeadH
	rule60(&t, x+20, rowY, w-40)
	label60(tr(i18n.KeyUiShelfSettings2c613103), x+20, rowY+12, 13, t.text, 500, w-40)
	inboxOpts := []int{40, 80, 120, 200}
	inboxLabels := []string{tr(i18n.KeyUiShelfSettings82168a81), tr(i18n.KeyUiShelfSettings8c17c6be), tr(i18n.KeyUiShelfSettingsEb14a18a), tr(i18n.KeyUiShelfSettings2f00b491)}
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
	Button60(&t, tr(i18n.KeyUiShelfSettingsFbf8306f), x+w-328, rowY+10, 96, 30, tr(i18n.KeyUiImAggregator60Ac210d6e), "", 1, canAct && inboxUnread > 0, func() {
		a.command("inboxMarkAllRead", map[string]any{})
	}).Label(tr(i18n.KeyUiShelfSettingsFbf8306f)).Style(s.Radius(15))
	Button60(&t, tr(i18n.KeyUiShelfSettings3eb7d0c7), x+w-224, rowY+10, 96, 30, tr(i18n.KeyUiShelfSettings7cc7f07a), "", 1, canAct, func() {
		a.command("inboxRefresh", map[string]any{})
	}).Label(tr(i18n.KeyUiShelfSettings3eb7d0c7)).Style(s.Radius(15))
	Button60(&t, tr(i18n.KeyUiShelfSettings748a80f6), x+w-120, rowY+10, 100, 30, tr(i18n.KeyUiShelfSettingsA78bae66), "delete", 1, canAct && inboxCount > 0, func() {
		a.command("inboxClear", map[string]any{})
	}).Label(tr(i18n.KeyUiShelfSettings748a80f6)).Style(s.Radius(15))
	if inboxErr != "" {
		wrappedLabel60(inboxErr, x+20, rowY+46, 11.5, t.red, 500, w-40)
	}

	return cursor + inboxH + 16
}
