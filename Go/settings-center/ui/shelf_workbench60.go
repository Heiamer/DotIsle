package ui

import (
	"fmt"
	"path/filepath"
	"strings"
	"time"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// shelfWorkbench60Page 「暂存与剪贴板」6.0 效率工作台：
// 顶部两张状态卡（点击切换分区，右侧为总开关）+ 当前分区内容 + 可折叠高级参数抽屉，
// 完整对接原生本地文件/文件夹选取、Win32 OLE 拖出、TTL 自动过期清理、隐私剪贴板检索。通知收件箱位于「通知与 IM」页。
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

	cursor = a.shelfOverviewStrip60(&t, x, cursor, w, clipSnap, len(shelfItems), len(clipItems), canAct) + 14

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

// shelfOverviewStrip60 draws one card per section: click to open it, switch it on the right.
func (a *App) shelfOverviewStrip60(t *tokens60, x, y, w float32, clipSnap map[string]any, shelfCnt, clipCnt int, canAct bool) float32 {
	const gap, cardH = themes.CardGap60, float32(78)
	shelfOn := a.leafBool("FileShelfEnabled", true)
	clipOn := a.leafBool("ClipboardHistoryEnabled", false)
	shelfMax := int(a.leafFloat("FileShelfMaxItems", 24))
	ttlHours := int(a.leafFloat("FileShelfTtlHours", 0))

	shelfMeta := fmt.Sprintf("容量上限 %d · 永久保留", shelfMax)
	if ttlHours > 0 {
		shelfMeta = fmt.Sprintf("容量上限 %d · %d 小时自动过期", shelfMax, ttlHours)
	}
	if a.leafBool("FileShelfAutoClearAfterDrag", false) {
		shelfMeta = fmt.Sprintf("容量上限 %d · 拖出后自动清理", shelfMax)
	}
	clipMeta := fmt.Sprintf("已拦截敏感/密码 %d 条", mapIntField(clipSnap, "privacySkipped"))
	if !clipOn {
		clipMeta = "隐私优先 · 默认关闭"
	}

	cards := [2]struct {
		icon, title, value, meta string
		key, toggle              string
		tone                     uint32
		on                       bool
	}{
		{"folder", "文件暂存架", fmt.Sprintf("%d 项", shelfCnt), shelfMeta, "FileShelfEnabled", "启用文件暂存架", boolColor(shelfOn, t.blue, t.muted), shelfOn},
		{"clipboard", "剪贴板历史", fmt.Sprintf("%d 条", clipCnt), clipMeta, "ClipboardHistoryEnabled", "启用剪贴板历史", boolColor(clipOn, t.green, t.muted), clipOn},
	}
	cw := (w - gap) / 2
	for i, c := range cards {
		cx := x + float32(i)*(cw+gap)
		a.renderShelfSummaryCard60(t, cx, y, cw, cardH, i, c.icon, c.title, c.value, c.meta, c.tone)
		toggle60(t, cx+cw-52, y+(cardH-24)/2, c.on, func() {
			a.retainDisabledPage60 = PageShelf60
			a.pushNative(c.key, !c.on)
		}).Disabled(!canAct).Label(c.toggle)
	}
	return y + cardH
}

func (a *App) renderShelfSummaryCard60(t *tokens60, x, y, w, h float32, tab int, icon, title, value, meta string, tone uint32) {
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
	pathSig := a.namedStringSignal("shelf-path", a.shelfPathDraft60)
	ui.Effect(func() {
		if v := pathSig.Get(); v != a.shelfPathDraft60 {
			a.shelfPathDraft60 = v
		}
	})
	inputW := max(float32(180), w-304)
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
	label60("支持拖入屏幕顶部灵动岛，或直接拖出至微信、浏览器与任意应用", x+14, cursor+64, 12, t.secondary, 400, max(120, w-364)).Style(s.Overflow(s.Clip))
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
		sizeBytes, _ := stateFloat(item, "sizeBytes")
		addedAt, _ := stateFloat(item, "addedAt")

		icName, extBadge, tone := shelfFileTone60(t, name, isDir, missing)
		card60(t, cx, cy, cardW, cardH, themes.RadiusCard60)
		iconTile60(t, icName, cx+14, cy+14, 38, tone)
		badgeW := badgeWidth60(extBadge)
		chip60(t, extBadge, cx+cardW-14-badgeW, cy+16, badgeW, 20, tone, false)

		label60(name, cx+62, cy+14, 13.5, t.text, 600, cardW-86-badgeW).Style(s.Overflow(s.Clip)).Tooltip(fullPath)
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
		actW := (cardW - 56 - 18) / 4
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
	captureW, clearW := buttonW60("抓取当前剪贴板", "add"), buttonW60("清空非置顶", "delete")
	searchW := max(float32(180), w-44-captureW-clearW)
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
	Button60(t, "clip-capture-now", x+w-22-clearW-captureW, cursor+12, captureW, 32, "抓取当前剪贴板", "add", ButtonKindPrimary, canAct && clipEnabled, func() {
		a.command("clipboardCapture", map[string]any{})
	})
	Button60(t, "清空非置顶剪贴板历史", x+w-14-clearW, cursor+12, clearW, 32, "清空非置顶", "delete", ButtonKindSecondary, canAct && len(items) > 0, func() {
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
		rightReserve := float32(232)
		if expandable {
			rightReserve = 316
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
			Button60(t, "clip-expand-"+itemID, x+w-304, btnY, 78, 30, boolText(expanded, "收起", "展开全文"), "", ButtonKindSecondary, true, func() {
				a.toggleClipboardItemExpanded(itemID)
				a.requestRebuild()
			})
		}
		Button60(t, "clip-copy-"+itemID, x+w-218, btnY, 60, 30, "复制", "", ButtonKindPrimary, canAct, func() {
			a.command("clipboardCopy", map[string]any{"id": itemID})
			a.pushToast("已回写到系统剪贴板")
		})
		Button60(t, "clip-pin-"+itemID, x+w-150, btnY, 82, 30, boolText(pinned, "取消置顶", "置顶"), "", ButtonKindSecondary, canAct, func() {
			a.command("clipboardPin", map[string]any{"id": itemID, "pinned": !pinned})
		})
		Button60(t, "clip-del-"+itemID, x+w-60, btnY, 48, 30, "删", "", ButtonKindSecondary, canAct, func() {
			a.command("clipboardRemove", map[string]any{"id": itemID})
		})
		cursor += rowH + 10
	}
	return cursor + 8
}

// ---------------------------------------------------------------------------
// Tab 2: 通知收件箱工作台（支持全部 / 未读 / 验证码三维筛选与一键打开来源应用）

func (a *App) shelfInboxTab60(t *tokens60, x, y, w float32, canAct bool, snap map[string]any, items []map[string]any) float32 {
	const gap, rowH = themes.CardGap60, float32(62)
	segmented60(t, []string{"全部", "未读", "验证码"}, x, y, 240, 34, a.inboxFilter60, func(i int) { a.inboxFilter60 = i })
	right := x + w
	place := func(label, text, icon string, kind int, enabled bool, run func()) {
		width := buttonW60(text, icon)
		right -= width
		Button60(t, label, right, y+1, width, 32, text, icon, kind, canAct && enabled, run).Label(label)
		right -= themes.SpaceSM60
	}
	sure := time.Since(a.inboxClearAt60) < 4*time.Second
	place("清空通知收件箱", boolText(sure, "确认清空", "清空"), "delete", boolKind(sure), len(items) > 0, func() {
		if !sure {
			a.inboxClearAt60 = time.Now()
			return
		}
		a.inboxClearAt60 = time.Time{}
		a.command("inboxClear", map[string]any{})
	})
	place("收件箱全部已读", "全部已读", "", ButtonKindSecondary, mapIntField(snap, "unreadCount") > 0, func() { a.command("inboxMarkAllRead", map[string]any{}) })
	place("刷新通知收件箱", "刷新", "", ButtonKindSecondary, true, func() { a.command("inboxRefresh", map[string]any{}) })
	y += 34 + gap
	if problem := stateString(snap, "", "error"); problem != "" {
		y = StatusBanner60(t, themes.ToneCritical, "", problem, "", x, y, w, "", nil) + gap
	}

	var shown []map[string]any
	for _, item := range items {
		if a.inboxFilter60 == 1 && item["read"] == true || a.inboxFilter60 == 2 && stateString(item, "", "verificationCode") == "" {
			continue
		}
		shown = append(shown, item)
	}
	if len(shown) == 0 {
		title := []string{"收件箱是空的", "没有未读通知", "没有验证码"}[min(max(a.inboxFilter60, 0), 2)]
		EmptyState60(t, "inbox", title, "新收到的系统通知和验证码会出现在这里。", x, y, w, 212, "", nil)
		return y + 212
	}
	card60(t, x, y, w, rowH*float32(len(shown)), themes.RadiusCard60)
	for i, item := range shown {
		a.inboxRow60(t, item, x, y+float32(i)*rowH, w, rowH, canAct, i > 0)
	}
	return y + rowH*float32(len(shown))
}

func (a *App) inboxRow60(t *tokens60, item map[string]any, x, y, w, h float32, canAct, divider bool) {
	const pad = themes.CardPad60
	if divider {
		rule60(t, x+pad+14, y, w-2*pad-14)
	}
	id, title, body := stateString(item, "", "id"), stateString(item, "", "title"), stateString(item, "", "body")
	unread, code := item["read"] != true, stateString(item, "", "verificationCode")
	if title == "" {
		title, body = boolText(body == "", "通知", body), ""
	}
	if unread {
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+pad-4), s.Top(y+(h-8)/2), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(t.blue))).IgnoreInput(true)
	}
	right := x + w - pad
	place := func(key, text string, kind int, run func()) {
		width := buttonW60(text, "")
		right -= width
		Button60(t, key+id, right, y+(h-30)/2, width, 30, text, "", kind, canAct, run).Label(text + " " + title)
		right -= 6
	}
	place("inbox-del-", "删除", ButtonKindSecondary, func() { a.command("inboxRemove", map[string]any{"id": id}) })
	if unread {
		place("inbox-read-", "已读", ButtonKindSecondary, func() { a.command("inboxMarkRead", map[string]any{"id": id, "read": true}) })
	}
	if stateString(item, "", "appId") != "" {
		place("inbox-open-", "打开", ButtonKindSecondary, func() { a.command("inboxAction", map[string]any{"id": id, "action": "openApp"}) })
	}
	if code != "" {
		place("inbox-otp-", "复制 "+code, ButtonKindPrimary, func() {
			a.command("inboxAction", map[string]any{"id": id, "action": "copyCode"})
			a.pushToast("已复制验证码 " + code)
		})
	}
	source := strings.Trim(stateString(item, "系统通知", "appName")+" · "+stateString(item, "", "clock"), " ·")
	rightLabel60(source, right-136, y+(h-18)/2, 130, 12, t.muted, false)
	left := x + pad + 14
	textW := right - 146 - left
	if body == "" {
		label60(title, left, y+(h-20)/2, 13.5, t.text, boolWeight(unread, 600, 400), textW).Tooltip(title)
		return
	}
	label60(title, left, y+12, 13.5, t.text, boolWeight(unread, 600, 400), textW).Tooltip(title)
	label60(body, left, y+34, 12, t.secondary, 400, textW).Tooltip(body)
}

// ---------------------------------------------------------------------------
// 折叠式高级参数抽屉（完整对接 6.0 后端 TTL 过期、拖出自动清理、单条体积与隐私策略）

func (a *App) shelfConfigDrawer60(t *tokens60, x, y, w float32, canAct bool) float32 {
	cardH := float32(358)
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

	// 3. 文件暂存自动过期时长（TTL）
	rowY += 56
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

	return y + cardH
}

func boolFloat32(cond bool, a, b float32) float32 {
	if cond {
		return a
	}
	return b
}
