package ui

import (
	"fmt"
	"path/filepath"
	"strings"
	"time"

	"dotisle/settings/island"
	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// shelfWorkbench60Page 「暂存与剪贴板」6.0 效率工作台：
// 顶部三合一状态概览卡（点击直达对应分区）+ 三段切换（文件暂存架 / 剪贴板历史 / 通知收件箱）+ 可折叠高级参数抽屉，
// 完整对接原生本地文件/文件夹选取、Win32 OLE 拖出、TTL 自动过期清理、隐私剪贴板检索与通知收件箱筛选。
func (a *App) shelfWorkbench60Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	canAct := a.Connected || a.onCommand != nil
	cursor := y

	shelfSnap := a.shelfSnapshotMap()
	clipSnap := a.clipboardSnapshotMap()
	inboxSnap := a.inboxSnapshotMap()
	shelfItems := shelfListItems60(shelfSnap)
	clipItems := shelfListItems60(clipSnap)
	inboxItems := shelfListItems60(inboxSnap)

	// 顶部三合一效率概览卡（文件暂存 / 剪贴板历史 / 通知收件箱）
	cursor = a.shelfOverviewStrip60(&t, x, cursor, w, shelfSnap, clipSnap, inboxSnap, len(shelfItems), len(clipItems), len(inboxItems)) + 14

	// 工作台三段导航条 + 当前分区实时总开关
	tabs := []string{
		fmt.Sprintf("文件暂存架 (%d)", len(shelfItems)),
		fmt.Sprintf("剪贴板历史 (%d)", len(clipItems)),
		fmt.Sprintf("通知收件箱 (%d)", len(inboxItems)),
	}
	segW := min(float32(430), w)
	segmented60(&t, tabs, x, cursor, segW, 34, a.shelfTab60, func(idx int) {
		a.shelfTab60 = idx
		a.requestRebuild()
	})

	renderSectionToggle := func(tx, ty, availW float32) {
		switch a.shelfTab60 {
		case 0:
			on := a.leafBool("FileShelfEnabled", true)
			label60(boolText(on, "拖放暂存已启用", "暂存架已停用"), tx+availW-154, ty+8, 12, boolColor(on, t.green, t.muted), 500, 104)
			toggle60(&t, tx+availW-44, ty+5, on, func() {
				a.pushNative("FileShelfEnabled", !on)
			}).Disabled(!canAct).Label("启用文件暂存架")
		case 1:
			on := a.leafBool("ClipboardHistoryEnabled", false)
			label60(boolText(on, "剪贴板监听中", "监听未开启"), tx+availW-154, ty+8, 12, boolColor(on, t.green, t.muted), 500, 104)
			toggle60(&t, tx+availW-44, ty+5, on, func() {
				a.pushNative("ClipboardHistoryEnabled", !on)
			}).Disabled(!canAct).Label("启用剪贴板历史")
		case 2:
			on := a.leafBool("NotificationInboxEnabled", true)
			label60(boolText(on, "收件箱同步中", "收件箱已停用"), tx+availW-154, ty+8, 12, boolColor(on, t.green, t.muted), 500, 104)
			toggle60(&t, tx+availW-44, ty+5, on, func() {
				a.pushNative("NotificationInboxEnabled", !on)
			}).Disabled(!canAct).Label("启用通知收件箱")
		}
	}
	if w-segW >= 240 {
		renderSectionToggle(x, cursor, w)
		cursor += 46
	} else {
		// 窄窗下自动将分区总开关折行至分段导航下方，确保任意合法窗口宽度下均可操作。
		cursor += 42
		renderSectionToggle(x, cursor, w)
		cursor += 40
	}

	// 可折叠高级参数设置面板（含 TTL 自动过期、拖出后自动移出、隐私保护与体积上限）
	if a.shelfConfigOpen60 {
		cursor = a.shelfConfigDrawer60(&t, x, cursor, w, canAct) + 14
	}

	switch a.shelfTab60 {
	case 0:
		return a.shelfFilesTab60(&t, x, cursor, w, canAct, shelfSnap, shelfItems)
	case 1:
		return a.shelfClipboardTab60(&t, x, cursor, w, canAct, clipSnap, clipItems)
	default:
		return a.shelfInboxTab60(&t, x, cursor, w, canAct, inboxSnap, inboxItems)
	}
}

// shelfOverviewStrip60 渲染顶部三张紧凑状态指标卡，直观呈现三项升级功能当前状态并支持点击直切。
func (a *App) shelfOverviewStrip60(t *tokens60, x, y, w float32, shelfSnap, clipSnap, inboxSnap map[string]any, shelfCnt, clipCnt, inboxCnt int) float32 {
	const gap float32 = 12
	const cardH float32 = 78
	shelfOn := a.leafBool("FileShelfEnabled", true)
	clipOn := a.leafBool("ClipboardHistoryEnabled", false)
	inboxOn := a.leafBool("NotificationInboxEnabled", true)
	shelfMax := int(a.leafFloat("FileShelfMaxItems", 24))
	ttlHours := int(a.leafFloat("FileShelfTtlHours", 0))
	clipSkipped := mapIntField(clipSnap, "privacySkipped")
	unread := mapIntField(inboxSnap, "unreadCount")

	shelfMeta := fmt.Sprintf("容量上限 %d · 永久保留", shelfMax)
	if ttlHours > 0 {
		shelfMeta = fmt.Sprintf("容量上限 %d · %d 小时自动过期", shelfMax, ttlHours)
	}
	if a.leafBool("FileShelfAutoClearAfterDrag", false) {
		shelfMeta = fmt.Sprintf("容量上限 %d · 拖出后自动清理", shelfMax)
	}
	clipMeta := fmt.Sprintf("已拦截敏感/密码 %d 条", clipSkipped)
	if !clipOn {
		clipMeta = "隐私优先 · 默认关闭"
	}
	inboxMeta := fmt.Sprintf("%d 条未读 · 支持验证码直达", unread)
	if !inboxOn {
		inboxMeta = "同步已暂停"
	}

	cards := [3]struct {
		tab                int
		icon, title, value string
		meta, badge        string
		tone               uint32
		activeBadge        bool
	}{
		{0, "folder", "文件暂存架", fmt.Sprintf("%d 项", shelfCnt), shelfMeta, boolText(shelfOn, "运行中", "已停用"), boolColor(shelfOn, t.blue, t.muted), shelfOn},
		{1, "clipboard", "剪贴板历史", fmt.Sprintf("%d 条", clipCnt), clipMeta, boolText(clipOn, "监听中", "未开启"), boolColor(clipOn, t.green, t.muted), clipOn},
		{2, "bell", "通知收件箱", fmt.Sprintf("%d 条", inboxCnt), inboxMeta, boolText(inboxOn, "同步中", "已停用"), boolColor(inboxOn, t.orange, t.muted), inboxOn},
	}

	cw := (w - gap*2) / 3
	if w < 660 {
		for i, c := range cards {
			cy := y + float32(i)*(cardH+8)
			a.renderShelfSummaryCard60(t, x, cy, w, cardH, c.tab, c.icon, c.title, c.value, c.meta, c.badge, c.tone, c.activeBadge)
		}
		return y + 3*cardH + 16
	}
	for i, c := range cards {
		cx := x + float32(i)*(cw+gap)
		a.renderShelfSummaryCard60(t, cx, y, cw, cardH, c.tab, c.icon, c.title, c.value, c.meta, c.badge, c.tone, c.activeBadge)
	}
	return y + cardH
}

func (a *App) renderShelfSummaryCard60(t *tokens60, x, y, w, h float32, tab int, icon, title, value, meta, badge string, tone uint32, activeBadge bool) {
	selected := a.shelfTab60 == tab
	btn := ui.ButtonBase().Key(fmt.Sprintf("shelf-overview-%d", tab)).Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(themes.RadiusCard60), s.Cursor(s.CursorPointer),
	).Label(title)
	if selected {
		btn.Style(s.Background(activeFill60(t)), s.BorderWidth(1), s.BorderColor(Col(t.blue)))
	} else {
		btn.Style(s.Background(Col(t.surface)), s.BorderWidth(1), hairline60(t), s.Hover(s.BorderColor(Col(t.blue))))
	}
	btn.OnClick(func() {
		a.shelfTab60 = tab
		a.requestRebuild()
	})
	btn.Children(func() {
		iconTile60(t, icon, 14, 20, 38, tone)
		label60(title, 62, 11, 12.5, t.secondary, 500, w-132).IgnoreInput(true)
		heading60(value, 62, 30, 16, t.text, w-132).IgnoreInput(true)
		chip60(t, badge, w-66, 12, 54, 20, tone, activeBadge)
		label60(meta, 62, 54, 11, t.muted, 400, w-74).Style(s.Overflow(s.Clip)).IgnoreInput(true)
	})
}

func (a *App) pickShelfFile60() {
	var owner uintptr
	if a.Win != nil {
		owner = a.Win.NativeHandle()
	}
	a.startAsync(func() {
		p := openFileDialog(owner, "选择要加入暂存架的文件", "所有文件\x00*.*\x00\x00", "")
		if strings.TrimSpace(p) == "" {
			return
		}
		a.applyAsync(func() {
			a.command("shelfAdd", map[string]any{"path": p})
		})
	}, nil)
}

func (a *App) pickShelfFolder60() {
	var owner uintptr
	if a.Win != nil {
		owner = a.Win.NativeHandle()
	}
	a.startAsync(func() {
		p := openFolderDialog(owner, "选择要加入暂存架的文件夹")
		if strings.TrimSpace(p) == "" {
			return
		}
		a.applyAsync(func() {
			a.command("shelfAdd", map[string]any{"path": p})
		})
	}, nil)
}

func shelfListItems60(snap map[string]any) []map[string]any {
	if snap == nil {
		return nil
	}
	raw, _ := snap["items"].([]any)
	out := make([]map[string]any, 0, len(raw))
	for _, entry := range raw {
		if m, ok := entry.(map[string]any); ok {
			out = append(out, m)
		}
	}
	return out
}

func formatBytesShort60(n float64) string {
	if n <= 0 {
		return "0 B"
	}
	switch {
	case n >= 1024*1024*1024:
		return fmt.Sprintf("%.1f GB", n/(1024*1024*1024))
	case n >= 1024*1024:
		return fmt.Sprintf("%.1f MB", n/(1024*1024))
	case n >= 1024:
		return fmt.Sprintf("%.1f KB", n/1024)
	default:
		return fmt.Sprintf("%.0f B", n)
	}
}

func formatAgoShort60(epoch float64) string {
	if epoch <= 0 {
		return ""
	}
	diff := time.Since(time.Unix(int64(epoch), 0))
	if diff < time.Minute {
		return "刚刚"
	}
	if diff < time.Hour {
		return fmt.Sprintf("%d 分钟前", int(diff.Minutes()))
	}
	if diff < 24*time.Hour {
		return fmt.Sprintf("%d 小时前", int(diff.Hours()))
	}
	return fmt.Sprintf("%d 天前", int(diff.Hours()/24))
}

func shelfFileTone60(t *tokens60, name string, isDir, missing bool) (string, string, uint32) {
	if missing {
		return "info", "失效", t.red
	}
	if isDir {
		return "folder", "DIR", t.blue
	}
	ext := strings.ToLower(strings.TrimPrefix(filepath.Ext(name), "."))
	label := strings.ToUpper(ext)
	if len(label) > 4 {
		label = label[:4]
	}
	if label == "" {
		label = "FILE"
	}
	switch ext {
	case "png", "jpg", "jpeg", "webp", "gif", "bmp", "svg":
		return "layers", label, t.focus
	case "zip", "7z", "rar", "tar", "gz":
		return "storage", label, t.orange
	case "go", "cpp", "h", "hpp", "ts", "tsx", "js", "py", "rs", "json", "md":
		return "terminal", label, t.green
	default:
		return "clipboard", label, t.blue
	}
}

// ---------------------------------------------------------------------------
// Tab 0: 文件暂存架网格工作台

func (a *App) shelfFilesTab60(t *tokens60, x, y, w float32, canAct bool, snap map[string]any, items []map[string]any) float32 {
	cursor := y
	missingCount := mapIntField(snap, "missingCount")
	shelfErr := stateString(snap, "", "error")
	ttlHours := int(a.leafFloat("FileShelfTtlHours", 0))

	// 顶部快捷操作条：原生选文件 / 选文件夹 + 粘贴路径直添 + 批量操作
	card60(t, x, cursor, w, 98, themes.RadiusCard60)
	pathSig := ui.NewSignal(a.shelfPathDraft60)
	ui.Effect(func() {
		if v := pathSig.Get(); v != a.shelfPathDraft60 {
			a.shelfPathDraft60 = v
		}
	})
	inputW := max(float32(180), w-292)
	inputBox := ui.Box().Style(
		s.Position(s.Absolute), s.Left(x+14), s.Top(cursor+12), s.Width(inputW), s.Height(32),
		s.Radius(themes.RadiusControl60), s.Background(Col(t.inset)), s.BorderWidth(1), hairline60(t),
	)
	inputBox.Children(func() {
		ui.TextInputBase(pathSig).
			Placeholder("粘贴本地文件或文件夹路径，或点击右侧直接选取…").
			Style(s.Position(s.Absolute), s.Left(10), s.Top(6), s.Width(inputW-20), s.Height(20), s.FixedLineHeight(20),
				s.Font(UIFont), s.FontSize(12.5), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0)).
			Label("暂存文件路径")
	})
	btnX := x + 14 + inputW + 8
	Button60(t, "shelf-add-path", btnX, cursor+12, 74, 32, "添加", "add", ButtonKindPrimary, canAct, func() {
		p := strings.Trim(strings.TrimSpace(a.shelfPathDraft60), "\"'")
		if p == "" {
			a.pushToast("请先输入或粘贴本地文件路径")
			return
		}
		a.shelfPathDraft60 = ""
		a.command("shelfAdd", map[string]any{"path": p})
	})
	Button60(t, "shelf-pick-file", btnX+82, cursor+12, 86, 32, "选文件", "folder", ButtonKindSecondary, canAct, a.pickShelfFile60)
	Button60(t, "shelf-pick-folder", btnX+174, cursor+12, 94, 32, "选文件夹", "folder", ButtonKindSecondary, canAct, a.pickShelfFolder60)

	// 第二行批量操作与拖出快捷键提示
	rule60(t, x+14, cursor+52, w-28)
	label60("支持拖入屏幕顶部灵动岛，或直接拖出至微信、浏览器与任意应用", x+14, cursor+64, 12, t.secondary, 400, max(80, w-454)).Style(s.Overflow(s.Clip))
	Button60(t, "shelf-drag-all", x+w-432, cursor+59, 82, 28, "全部拖出", "", ButtonKindPrimary, canAct && len(items) > 0, func() {
		a.command("shelfDragOut", map[string]any{})
	})
	Button60(t, "shelf-copy-all", x+w-344, cursor+59, 82, 28, "全部复制", "", ButtonKindSecondary, canAct && len(items) > 0, func() {
		a.command("shelfCopyToClipboard", map[string]any{})
	})
	Button60(t, "shelf-prune", x+w-256, cursor+59, 76, 28, "清理失效", "", ButtonKindSecondary, canAct && missingCount > 0, func() {
		a.command("shelfPruneMissing", map[string]any{})
	})
	Button60(t, "shelf-prune-expired", x+w-174, cursor+59, 78, 28, "清理过期", "", ButtonKindSecondary, canAct && len(items) > 0 && ttlHours > 0, func() {
		a.command("shelfPruneExpired", map[string]any{})
	})
	Button60(t, "清空文件暂存架", x+w-90, cursor+59, 76, 28, "清空", "delete", ButtonKindSecondary, canAct && len(items) > 0, func() {
		a.command("shelfClear", map[string]any{})
	})
	cursor += 110

	if shelfErr != "" {
		cursor = StatusBanner60(t, themes.ToneCritical, "", shelfErr, "", x, cursor, w, "", nil) + 12
	}

	if len(items) == 0 {
		dropH := float32(284)
		card60(t, x, cursor, w, dropH, themes.RadiusCard60)
		ui.Box().Style(
			s.Position(s.Absolute), s.Left(x+18), s.Top(cursor+18), s.Width(w-36), s.Height(168),
			s.Radius(14), s.Background(AlphaCol(t.blue, 0.045)), s.BorderWidth(1.2), s.BorderColor(AlphaCol(t.blue, 0.28)),
		).IgnoreInput(true)
		iconTile60(t, "folder", x+(w-44)/2, cursor+34, 44, t.blue)
		centered60("将任意文件或文件夹拖到屏幕顶部灵动岛", x+24, cursor+86, w-48, 22, 15, t.text, 600)
		centered60("仅保存路径引用、不复制体积；暂存后可随时拖出到微信、浏览器或任意目标应用。", x+36, cursor+112, w-72, 20, 12.5, t.secondary, 400)
		Button60(t, "shelf-empty-file", x+w/2-122, cursor+142, 116, 32, "选择本地文件", "add", ButtonKindPrimary, canAct, a.pickShelfFile60)
		Button60(t, "shelf-empty-dir", x+w/2+6, cursor+142, 116, 32, "选择文件夹", "folder", ButtonKindSecondary, canAct, a.pickShelfFolder60)

		// 底部三步高效流说明卡
		tips := [3]struct {
			icon, title, desc string
			tone              uint32
		}{
			{"open_with", "拖入灵动岛即暂存", "跨应用传递文件，免切桌面翻目录", t.blue},
			{"clock", "支持自动过期与清理", "右上角参数设置可配 TTL 与拖出自动清空", t.green},
			{"clipboard", "原生拖出 / CF_HDROP", "卡片支持一键拖出或复制为系统文件对象", t.orange},
		}
		const tipGap float32 = 12
		tipW := (w - 36 - tipGap*2) / 3
		for i, tip := range tips {
			tx := x + 18 + float32(i)*(tipW+tipGap)
			ty := cursor + 200
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(tx), s.Top(ty), s.Width(tipW), s.Height(66),
				s.Radius(themes.RadiusInset60), s.Background(Col(t.inset)),
			).IgnoreInput(true)
			iconTile60(t, tip.icon, tx+10, ty+15, 36, tip.tone)
			label60(tip.title, tx+54, ty+13, 12.5, t.text, 600, tipW-62).Style(s.Overflow(s.Clip))
			label60(tip.desc, tx+54, ty+34, 11, t.secondary, 400, tipW-62).Style(s.Overflow(s.Clip))
		}
		return cursor + dropH + 16
	}

	// 多列文件暂存卡片网格（完整支持原生 OLE 拖出、打开、定位、复制与移除）
	const gap float32 = 12
	cols := 2
	if w >= 960 {
		cols = 3
	}
	cardW := (w - float32(cols-1)*gap) / float32(cols)
	const cardH float32 = 136
	for i, item := range items {
		col, row := i%cols, i/cols
		cx := x + float32(col)*(cardW+gap)
		cy := cursor + float32(row)*(cardH+gap)
		id := stateString(item, "", "id")
		name := stateString(item, "未命名文件", "name")
		fullPath := stateString(item, "", "path")
		isDir := item["isDirectory"] == true
		missing := item["missing"] == true
		pinned := item["pinned"] == true
		sizeBytes, _ := stateFloat(item, "sizeBytes")
		addedAt, _ := stateFloat(item, "addedAt")

		icName, extBadge, tone := shelfFileTone60(t, name, isDir, missing)
		card60(t, cx, cy, cardW, cardH, themes.RadiusCard60)
		if pinned {
			ui.Box().Style(s.Position(s.Absolute), s.Left(cx), s.Top(cy+14), s.Width(3), s.Height(cardH-28), s.Radius(1.5), s.Background(Col(t.blue))).IgnoreInput(true)
		}
		iconTile60(t, icName, cx+14, cy+14, 38, tone)
		if pinned {
			chip60(t, "置顶", cx+cardW-104, cy+16, 42, 20, t.blue, true)
		}
		chip60(t, extBadge, cx+cardW-56, cy+16, 42, 20, tone, false)

		titleReserve := float32(124)
		if pinned {
			titleReserve = 170
		}
		label60(name, cx+62, cy+14, 13.5, t.text, 600, max(60, cardW-titleReserve)).Style(s.Overflow(s.Clip)).Tooltip(fullPath)
		meta := formatBytesShort60(sizeBytes)
		if isDir {
			meta = "文件夹"
		}
		if missing {
			meta = "原文件已移动或删除"
		} else if ago := formatAgoShort60(addedAt); ago != "" {
			meta += " · " + ago
		}
		label60(meta, cx+62, cy+36, 11.5, boolColor(missing, t.red, t.secondary), 400, cardW-76).Style(s.Overflow(s.Clip))
		label60(fullPath, cx+14, cy+64, 11, t.muted, 400, cardW-28).Style(s.Overflow(s.Clip)).Tooltip(fullPath)

		rule60(t, cx+12, cy+88, cardW-24)
		actW := (cardW - 56 - 24) / 5
		itemID := id
		Button60(t, "shelf-drag-"+itemID, cx+12, cy+97, actW, 26, "拖出", "", ButtonKindPrimary, canAct && !missing, func() {
			a.command("shelfDragOut", map[string]any{"id": itemID})
		})
		Button60(t, "shelf-open-"+itemID, cx+12+actW+6, cy+97, actW, 26, "打开", "", ButtonKindSecondary, canAct && !missing, func() {
			a.command("shelfOpen", map[string]any{"id": itemID})
		})
		Button60(t, "shelf-reveal-"+itemID, cx+12+(actW+6)*2, cy+97, actW, 26, "定位", "", ButtonKindSecondary, canAct && !missing, func() {
			a.command("shelfReveal", map[string]any{"id": itemID})
		})
		Button60(t, "shelf-copy-"+itemID, cx+12+(actW+6)*3, cy+97, actW, 26, "复制", "", ButtonKindSecondary, canAct && !missing, func() {
			a.command("shelfCopyToClipboard", map[string]any{"id": itemID})
		})
		Button60(t, "shelf-pin-"+itemID, cx+12+(actW+6)*4, cy+97, actW, 26, boolText(pinned, "取消置顶", "置顶"), "", boolBtnKind(pinned), canAct, func() {
			a.command("shelfPin", map[string]any{"id": itemID, "pinned": !pinned})
		})
		delBtn := ui.ButtonBase().Key("shelf-del-"+itemID).Style(
			s.Position(s.Absolute), s.Left(cx+cardW-32), s.Top(cy+97), s.Width(22), s.Height(26),
			s.Radius(6), s.Justify(s.Center), s.Align(s.Center), s.Cursor(s.CursorPointer),
			s.Hover(s.Background(AlphaCol(t.red, 0.14))),
		).Label("移除暂存文件 " + name).Tooltip("从暂存架移除")
		delBtn.OnClick(func() {
			if canAct {
				a.command("shelfRemove", map[string]any{"id": itemID})
			}
		})
		delBtn.Children(func() {
			ui.Icon(Symbol("close")).Style(s.FontSize(13), s.TextColor(Col(t.secondary)))
		})
	}
	rows := (len(items) + cols - 1) / cols
	return cursor + float32(rows)*(cardH+gap) + 12
}

// ---------------------------------------------------------------------------
// Tab 1: 剪贴板历史搜索流

func (a *App) shelfClipboardTab60(t *tokens60, x, y, w float32, canAct bool, snap map[string]any, items []map[string]any) float32 {
	cursor := y
	clipEnabled := a.leafBool("ClipboardHistoryEnabled", false)
	clipSkipped := mapIntField(snap, "privacySkipped")
	clipErr := stateString(snap, "", "error")

	if !clipEnabled {
		cursor = StatusBanner60(t, themes.ToneAccent, "隐私优先 · 默认关闭",
			"开启剪贴板历史后，将自动记录最近复制的文本、图片与文件，同时默认跳过密码管理器与一次性验证码。",
			"", x, cursor, w, "立即启用", func() {
				if canAct {
					a.pushNative("ClipboardHistoryEnabled", true)
				}
			}) + 12
	}
	if clipErr != "" {
		cursor = StatusBanner60(t, themes.ToneCritical, "", clipErr, "", x, cursor, w, "", nil) + 12
	}

	// 顶部搜索与类型筛选栏（Signal 持久化在 App 上并赋予稳定 Key，避免每键重建导致失焦）
	card60(t, x, cursor, w, 98, themes.RadiusCard60)
	if a.clipSearchSig60 == nil {
		a.clipSearchSig60 = ui.NewSignal(a.clipSearch60)
	} else if a.clipSearchSig60.Peek() != a.clipSearch60 {
		a.clipSearchSig60.Set(a.clipSearch60)
	}
	searchSig := a.clipSearchSig60
	ui.Effect(func() {
		if v := searchSig.Get(); v != a.clipSearch60 {
			a.clipSearch60 = v
			a.requestRebuild()
		}
	})
	searchW := max(float32(180), w-280)
	searchBox := ui.Box().Key("clip-search-box").Style(
		s.Position(s.Absolute), s.Left(x+14), s.Top(cursor+12), s.Width(searchW), s.Height(32),
		s.Radius(themes.RadiusControl60), s.Background(Col(t.inset)), s.BorderWidth(1), hairline60(t),
	)
	searchBox.Children(func() {
		icon60("search", 10, 8, 15, t.muted).IgnoreInput(true)
		ui.TextInputBase(searchSig).Key("clip-search-input").
			Placeholder("搜索剪贴板正文、来源应用或文件名…").
			Style(s.Position(s.Absolute), s.Left(30), s.Top(6), s.Width(searchW-38), s.Height(20), s.FixedLineHeight(20),
				s.Font(UIFont), s.FontSize(12.5), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0))
	})
	Button60(t, "clip-capture-now", x+w-254, cursor+12, 128, 32, "抓取当前剪贴板", "add", ButtonKindPrimary, canAct && clipEnabled, func() {
		a.command("clipboardCapture", map[string]any{})
	})
	Button60(t, "清空非置顶剪贴板历史", x+w-118, cursor+12, 104, 32, "清空非置顶", "delete", ButtonKindSecondary, canAct && len(items) > 0, func() {
		a.command("clipboardClear", map[string]any{"includePinned": false})
	})

	// 筛选胶囊 + 隐私拦截统计
	filterNames := []string{"全部", "文本", "图片", "文件", "已置顶"}
	segmented60(t, filterNames, x+14, cursor+54, min(float32(340), w-220), 30, a.clipKindFilter60, func(idx int) {
		a.clipKindFilter60 = idx
		a.requestRebuild()
	})
	rightLabel60(fmt.Sprintf("已拦截敏感/密码 %d 条", clipSkipped), x+w-200, cursor+61, 186, 12, t.secondary, false)
	cursor += 110

	// 按搜索与筛选过滤记录
	kw := strings.ToLower(strings.TrimSpace(a.clipSearch60))
	filtered := make([]map[string]any, 0, len(items))
	for _, it := range items {
		kind := strings.ToLower(stateString(it, "text", "kind"))
		pinned := it["pinned"] == true
		switch a.clipKindFilter60 {
		case 1:
			if kind != "text" {
				continue
			}
		case 2:
			if kind != "image" {
				continue
			}
		case 3:
			if kind != "files" && kind != "file" {
				continue
			}
		case 4:
			if !pinned {
				continue
			}
		}
		if kw != "" {
			hay := strings.ToLower(stateString(it, "", "preview") + " " + stateString(it, "", "text") + " " + stateString(it, "", "sourceApp"))
			if !strings.Contains(hay, kw) {
				continue
			}
		}
		filtered = append(filtered, it)
	}

	if len(filtered) == 0 {
		EmptyState60(t, "clipboard", "暂无匹配的剪贴板记录",
			boolText(clipEnabled, "复制任意文本、截图或文件后将自动出现在这里，支持一键回写与置顶收藏。", "启用剪贴板历史后即可开始记录。"),
			x, cursor, w, 196, "", nil)
		return cursor + 208
	}

	// 渲染剪贴板流（首条在未筛选时放大为 Hero 卡，其余为紧凑精致列表项）
	for i, it := range filtered {
		id := stateString(it, "", "id")
		kind := strings.ToLower(stateString(it, "text", "kind"))
		preview := stateString(it, "", "preview")
		fullText := stateString(it, "", "text")
		if preview == "" {
			preview = fullText
		}
		if fullText == "" {
			fullText = preview
		}
		sourceApp := stateString(it, "", "sourceApp")
		imagePath := stateString(it, "", "imagePath")
		imageHash := stateString(it, "", "imageHash")
		pinned := it["pinned"] == true
		byteLen, _ := stateFloat(it, "byteLength")
		copiedAt, _ := stateFloat(it, "copiedAt")
		imgW, _ := stateFloat(it, "imageWidth")
		imgH, _ := stateFloat(it, "imageHeight")

		iconName, kindTag, tone := "clipboard", "文本", t.orange
		var thumbBmp *ui.Bitmap
		if kind == "image" {
			iconName, kindTag, tone = "layers", "图片", t.blue
			if preview == "" && imgW > 0 && imgH > 0 {
				preview = fmt.Sprintf("剪贴板图片 %.0f × %.0f", imgW, imgH)
			}
			if imagePath != "" {
				thumbBmp = a.clipboardThumbnailBitmap(imagePath, imageHash)
			}
		} else if kind == "files" || kind == "file" {
			iconName, kindTag, tone = "folder", "文件", t.green
		}
		if preview == "" {
			preview = "（空条目）"
		}
		previewOneLine := strings.ReplaceAll(strings.ReplaceAll(strings.TrimSpace(preview), "\r\n", " "), "\n", " ")

		metaParts := []string{kindTag}
		if sourceApp != "" {
			metaParts = append(metaParts, sourceApp)
		}
		if byteLen > 0 {
			metaParts = append(metaParts, formatBytesShort60(byteLen))
		}
		if ago := formatAgoShort60(copiedAt); ago != "" {
			metaParts = append(metaParts, ago)
		}
		metaLine := strings.Join(metaParts, " · ")

		expandable := kind == "text" && isLongClipboardText(fullText)
		expanded := expandable && a.isClipboardItemExpanded(id)

		leftOffset := float32(64)
		if kind == "image" && thumbBmp != nil {
			leftOffset = 84
		}
		rightReserve := float32(272)
		if expandable {
			rightReserve = 346
		}
		textW := max(float32(120), w-leftOffset-rightReserve)

		var expandedLines []string
		rowH := float32(72)
		if i == 0 && a.clipKindFilter60 == 0 && kw == "" {
			rowH = 84
		}
		if kind == "image" && thumbBmp != nil && rowH < 78 {
			rowH = 78
		}
		if expanded {
			expandedLines = wrapClipboardFullLines(fullText, textW, 10)
			calcH := float32(48) + float32(len(expandedLines))*19
			if calcH > rowH {
				rowH = calcH
			}
		}

		card60(t, x, cursor, w, rowH, themes.RadiusCard60)
		if pinned {
			ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(cursor+14), s.Width(3), s.Height(rowH-28), s.Radius(1.5), s.Background(Col(t.blue))).IgnoreInput(true)
		}
		if kind == "image" && thumbBmp != nil {
			thumbY := cursor + (rowH-44)/2
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(x+14), s.Top(thumbY), s.Width(58), s.Height(44),
				s.Radius(8), s.Background(Col(t.inset)), s.BorderWidth(1), s.BorderColor(AlphaCol(t.text, 0.10)),
				s.Overflow(s.Clip),
			).IgnoreInput(true).Children(func() {
				ui.Image(thumbBmp).Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(58), s.Height(44)).IgnoreInput(true)
			})
		} else {
			iconTile60(t, iconName, x+16, cursor+(rowH-36)/2, 36, tone)
		}

		itemID := id
		if expanded {
			lineY := cursor + 12
			for _, ln := range expandedLines {
				label60(ln, x+leftOffset, lineY, 12.5, t.text, 500, textW).Style(s.Overflow(s.Clip))
				lineY += 19
			}
		} else {
			label60(previewOneLine, x+leftOffset, cursor+14, boolFloat32(rowH > 76, 14, 13.5), t.text, 600, textW).Style(s.Overflow(s.Clip)).Tooltip(fullText)
		}
		label60(metaLine, x+leftOffset, cursor+rowH-26, 11.5, t.secondary, 400, textW).Style(s.Overflow(s.Clip))

		btnY := cursor + (rowH-30)/2
		if expanded {
			btnY = cursor + 12
		}
		if expandable {
			Button60(t, "clip-expand-"+itemID, x+w-334, btnY, 68, 30, boolText(expanded, "收起", "展开全文"), "", ButtonKindSecondary, true, func() {
				a.toggleClipboardItemExpanded(itemID)
				a.requestRebuild()
			})
		}
		Button60(t, "clip-paste-"+itemID, x+w-260, btnY, 60, 30, "粘贴", "", ButtonKindPrimary, canAct, func() {
			if a.onCommand != nil {
				a.command("clipboardPaste", map[string]any{"id": itemID})
				return
			}
			a.startAsync(func() {
				reply, err := island.Request("clipboardPaste", map[string]any{"id": itemID})
				a.applyAsync(func() {
					if err != nil {
						a.pushToast("自动粘贴失败：" + err.Error())
						return
					}
					msg := stateString(reply, "", "message")
					if reply["pasted"] == true {
						if msg == "" {
							msg = "已自动粘贴到上一个活动窗口"
						}
						a.pushToast(msg)
					} else if reply["copied"] == true {
						if msg == "" {
							msg = "已回写到系统剪贴板，请手动 Ctrl+V 粘贴"
						}
						a.pushToast(msg)
					} else {
						if msg == "" {
							msg = "剪贴板自动粘贴未成功，请重试"
						}
						a.pushToast(msg)
					}
				})
			}, nil)
		})
		Button60(t, "clip-copy-"+itemID, x+w-194, btnY, 62, 30, "复制", "", ButtonKindSecondary, canAct, func() {
			a.command("clipboardCopy", map[string]any{"id": itemID})
			a.pushToast("已回写到系统剪贴板")
		})
		Button60(t, "clip-pin-"+itemID, x+w-126, btnY, 64, 30, boolText(pinned, "取消置顶", "置顶"), "", ButtonKindSecondary, canAct, func() {
			a.command("clipboardPin", map[string]any{"id": itemID, "pinned": !pinned})
		})
		Button60(t, "clip-del-"+itemID, x+w-56, btnY, 44, 30, "删", "", ButtonKindSecondary, canAct, func() {
			a.command("clipboardRemove", map[string]any{"id": itemID})
		})
		cursor += rowH + 10
	}
	return cursor + 8
}

// ---------------------------------------------------------------------------
// Tab 2: 通知收件箱工作台（支持全部 / 未读 / 验证码三维筛选与一键打开来源应用）

func (a *App) shelfInboxTab60(t *tokens60, x, y, w float32, canAct bool, snap map[string]any, items []map[string]any) float32 {
	cursor := y
	unread := mapIntField(snap, "unreadCount")
	inboxErr := stateString(snap, "", "error")

	card60(t, x, cursor, w, 118, themes.RadiusCard60)
	label60(fmt.Sprintf("共 %d 条系统通知 · %d 条未读", len(items), unread), x+16, cursor+14, 13.5, t.text, 600, max(120, w-340))
	label60("专注系统通知与验证码归档回看；实时暂停、权限与 IM 消息聚合请前往「通知与 IM」。", x+16, cursor+36, 11.5, t.secondary, 400, max(120, w-340)).Style(s.Overflow(s.Clip))
	Button60(t, "收件箱全部已读", x+w-312, cursor+10, 92, 30, "全部已读", "", ButtonKindSecondary, canAct && unread > 0, func() {
		a.command("inboxMarkAllRead", map[string]any{})
	})
	Button60(t, "刷新通知收件箱", x+w-212, cursor+10, 92, 30, "刷新状态", "", ButtonKindSecondary, canAct, func() {
		a.command("inboxRefresh", map[string]any{})
	})
	Button60(t, "清空通知收件箱", x+w-112, cursor+10, 96, 30, "清空收件箱", "delete", ButtonKindSecondary, canAct && len(items) > 0, func() {
		a.command("inboxClear", map[string]any{})
	})
	rule60(t, x+16, cursor+62, w-32)
	segInboxW := min(float32(280), w-164)
	if !a.hubModuleEnabled("notifications") {
		segInboxW = min(float32(280), w-32)
	}
	segmented60(t, []string{"全部通知", "仅未读", "含验证码"}, x+16, cursor+74, max(float32(180), segInboxW), 28, a.inboxFilter60, func(idx int) {
		a.inboxFilter60 = idx
		a.requestRebuild()
	})
	if a.hubModuleEnabled("notifications") {
		Button60(t, "跳转通知与IM", x+w-132, cursor+74, 116, 28, "前往通知与 IM", "", ButtonKindText, true, func() {
			a.navigate(PageNotifications)
		})
	}
	cursor += 130

	if inboxErr != "" {
		cursor = StatusBanner60(t, themes.ToneCritical, "", inboxErr, "", x, cursor, w, "", nil) + 12
	}

	filtered := make([]map[string]any, 0, len(items))
	for _, it := range items {
		read := it["read"] == true
		otp := stateString(it, "", "verificationCode")
		switch a.inboxFilter60 {
		case 1:
			if read {
				continue
			}
		case 2:
			if otp == "" {
				continue
			}
		}
		filtered = append(filtered, it)
	}

	if len(filtered) == 0 {
		emptyTitle := "收件箱暂无通知"
		if a.inboxFilter60 == 1 {
			emptyTitle = "所有通知均已读"
		} else if a.inboxFilter60 == 2 {
			emptyTitle = "暂无含验证码的通知"
		}
		EmptyState60(t, "bell", emptyTitle, "系统通知、IM 消息与验证码到达后将自动汇集于此，方便随时回看、一键复制或打开来源应用。", x, cursor, w, 196, "", nil)
		return cursor + 208
	}

	for _, it := range filtered {
		id := stateString(it, "", "id")
		appName := stateString(it, "系统通知", "appName")
		appID := stateString(it, "", "appId")
		title := stateString(it, "", "title")
		body := stateString(it, "", "body")
		clock := stateString(it, "", "clock")
		read := it["read"] == true
		otp := stateString(it, "", "verificationCode")

		rowH := float32(78)
		card60(t, x, cursor, w, rowH, themes.RadiusCard60)
		if !read {
			ui.Box().Style(s.Position(s.Absolute), s.Left(x+14), s.Top(cursor+22), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(t.blue))).IgnoreInput(true)
		}
		rightReserve := float32(150)
		if appID != "" {
			rightReserve += 68
		}
		if otp != "" {
			rightReserve += 130
		}
		label60(appName+" · "+clock, x+30, cursor+12, 11.5, t.secondary, 500, max(120, w-rightReserve-40))
		label60(boolText(title != "", title, body), x+30, cursor+30, 14, t.text, 600, max(120, w-rightReserve-40)).Style(s.Overflow(s.Clip))
		if title != "" && body != "" {
			label60(body, x+30, cursor+52, 12, t.secondary, 400, max(120, w-rightReserve-40)).Style(s.Overflow(s.Clip))
		}

		itemID := id
		btnY := cursor + (rowH-30)/2
		rx := x + w - 16
		Button60(t, "inbox-del-"+itemID, rx-48, btnY, 48, 30, "删除", "", ButtonKindSecondary, canAct, func() {
			a.command("inboxRemove", map[string]any{"id": itemID})
		})
		rx -= 56
		if !read {
			Button60(t, "inbox-read-"+itemID, rx-64, btnY, 64, 30, "标已读", "", ButtonKindSecondary, canAct, func() {
				a.command("inboxMarkRead", map[string]any{"id": itemID, "read": true})
			})
			rx -= 72
		}
		if appID != "" {
			Button60(t, "inbox-open-"+itemID, rx-60, btnY, 60, 30, "打开", "", ButtonKindSecondary, canAct, func() {
				a.command("inboxAction", map[string]any{"id": itemID, "action": "openApp"})
			})
			rx -= 68
		}
		if otp != "" {
			Button60(t, "inbox-otp-"+itemID, rx-124, btnY, 124, 30, "复制 "+otp, "", ButtonKindPrimary, canAct, func() {
				a.command("inboxAction", map[string]any{"id": itemID, "action": "copyCode"})
				a.pushToast("已复制验证码 " + otp)
			})
		}
		cursor += rowH + 10
	}
	return cursor + 8
}

// ---------------------------------------------------------------------------
// 折叠式高级参数抽屉（完整对接 6.0 后端 TTL 过期、拖出自动清理、单条体积与隐私策略）

func (a *App) shelfConfigDrawer60(t *tokens60, x, y, w float32, canAct bool) float32 {
	cardH := float32(454)
	card60(t, x, y, w, cardH, themes.RadiusCard60)
	heading60("工作台参数与隐私策略", x+18, y+14, 14, t.text, 240)
	rule60(t, x+18, y+44, w-36)

	// 1. 跳过敏感剪贴板内容
	clipExclude := a.leafBool("ClipboardExcludeSensitive", true)
	label60("跳过密码管理器与验证码内容", x+18, y+54, 13, t.text, 600, w-120)
	label60("自动识别 Windows 隐私标记与一次性验证码（fail-closed）", x+18, y+74, 11.5, t.secondary, 400, w-120)
	toggle60(t, x+w-58, y+60, clipExclude, func() {
		a.pushNative("ClipboardExcludeSensitive", !clipExclude)
	}).Disabled(!canAct).Label("跳过敏感剪贴板内容")

	// 2. 拖出完成后自动移出暂存架
	rowY := y + 102
	rule60(t, x+18, rowY, w-36)
	autoClearDrag := a.leafBool("FileShelfAutoClearAfterDrag", false)
	label60("拖出文件后自动移出暂存架", x+18, rowY+10, 13, t.text, 600, w-120)
	label60("通过灵动岛或工作台成功拖出到目标应用后，自动释放该暂存条目", x+18, rowY+30, 11.5, t.secondary, 400, w-120)
	toggle60(t, x+w-58, rowY+16, autoClearDrag, func() {
		a.pushNative("FileShelfAutoClearAfterDrag", !autoClearDrag)
	}).Disabled(!canAct).Label("拖出后自动移出暂存架")

	// 2.5 默认拖出语义（复制 / 移动）
	rowY += 56
	rule60(t, x+18, rowY, w-36)
	dragMode := a.leafString("FileShelfDragMode", "copy")
	dragModeSel := 0
	if dragMode == "move" {
		dragModeSel = 1
	}
	label60("默认拖出语义", x+18, rowY+14, 12.5, t.text, 500, 120)
	segmented60(t, []string{"复制文件（安全默认）", "移动文件"}, x+144, rowY+8, w-162, 30, dragModeSel, func(idx int) {
		if !canAct {
			return
		}
		if idx == 1 {
			a.pushNative("FileShelfDragMode", "move")
		} else {
			a.pushNative("FileShelfDragMode", "copy")
		}
	})

	// 3. 文件暂存自动过期时长（TTL）
	rowY += 48
	rule60(t, x+18, rowY, w-36)
	ttlCur := int(a.leafFloat("FileShelfTtlHours", 0))
	ttlOpts := []int{0, 24, 72, 168}
	ttlLabels := []string{"永不过期", "24 小时", "72 小时", "7 天"}
	ttlSel := 0
	for i, v := range ttlOpts {
		if ttlCur == v {
			ttlSel = i
			break
		}
	}
	label60("暂存自动过期", x+18, rowY+14, 12.5, t.text, 500, 120)
	segmented60(t, ttlLabels, x+144, rowY+8, w-162, 30, ttlSel, func(idx int) {
		if canAct && idx >= 0 && idx < len(ttlOpts) {
			a.pushNative("FileShelfTtlHours", ttlOpts[idx])
		}
	})

	// 4. 最大暂存数量
	rowY += 48
	shelfMax := int(a.leafFloat("FileShelfMaxItems", 24))
	shelfOpts := []int{12, 24, 50, 100}
	shelfLabels := []string{"12 个", "24 个", "50 个", "100 个"}
	shelfSel := 1
	for i, v := range shelfOpts {
		if shelfMax == v {
			shelfSel = i
			break
		}
	}
	label60("文件暂存上限", x+18, rowY+14, 12.5, t.text, 500, 120)
	segmented60(t, shelfLabels, x+144, rowY+8, w-162, 30, shelfSel, func(idx int) {
		if canAct && idx >= 0 && idx < len(shelfOpts) {
			a.pushNative("FileShelfMaxItems", shelfOpts[idx])
		}
	})

	// 5. 剪贴板保留条数上限
	rowY += 48
	clipMax := int(a.leafFloat("ClipboardMaxItems", 50))
	clipOpts := []int{20, 50, 100, 200}
	clipLabels := []string{"20 条", "50 条", "100 条", "200 条"}
	clipSel := 1
	for i, v := range clipOpts {
		if clipMax == v {
			clipSel = i
			break
		}
	}
	label60("剪贴板保留上限", x+18, rowY+14, 12.5, t.text, 500, 120)
	segmented60(t, clipLabels, x+144, rowY+8, w-162, 30, clipSel, func(idx int) {
		if canAct && idx >= 0 && idx < len(clipOpts) {
			a.pushNative("ClipboardMaxItems", clipOpts[idx])
		}
	})

	// 6. 剪贴板单条最大体积
	rowY += 48
	clipBytes := int(a.leafFloat("ClipboardMaxItemBytes", 65536))
	byteOpts := []int{16384, 65536, 131072, 262144}
	byteLabels := []string{"16 KB", "64 KB", "128 KB", "256 KB"}
	byteSel := 1
	for i, v := range byteOpts {
		if clipBytes == v {
			byteSel = i
			break
		}
	}
	label60("单条文本上限", x+18, rowY+14, 12.5, t.text, 500, 120)
	segmented60(t, byteLabels, x+144, rowY+8, w-162, 30, byteSel, func(idx int) {
		if canAct && idx >= 0 && idx < len(byteOpts) {
			a.pushNative("ClipboardMaxItemBytes", byteOpts[idx])
		}
	})

	// 7. 收件箱保留上限
	rowY += 48
	inboxMax := int(a.leafFloat("NotificationInboxMaxItems", 80))
	inboxOpts := []int{40, 80, 120, 200}
	inboxLabels := []string{"40 条", "80 条", "120 条", "200 条"}
	inboxSel := 1
	for i, v := range inboxOpts {
		if inboxMax == v {
			inboxSel = i
			break
		}
	}
	label60("收件箱保留上限", x+18, rowY+14, 12.5, t.text, 500, 120)
	segmented60(t, inboxLabels, x+144, rowY+8, w-162, 30, inboxSel, func(idx int) {
		if canAct && idx >= 0 && idx < len(inboxOpts) {
			a.pushNative("NotificationInboxMaxItems", inboxOpts[idx])
		}
	})

	return y + cardH
}

func boolFloat32(cond bool, a, b float32) float32 {
	if cond {
		return a
	}
	return b
}
