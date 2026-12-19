package ui

import (
	"fmt"
	"strings"

	"dotisle/settings/desktop"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

func (a *App) appleWidgetsGallery(c *ui.Context, x, y, w float32) float32 {
	p := &a.Palette
	t := theme60(p)
	placedCount := a.widgetCount()
	tab := a.widgetLibraryTab()
	tabLabels := []string{
		fmt.Sprintf("已摆放组件 (%d)", placedCount),
		fmt.Sprintf("组件库 (%d)", len(widgetKindLabels)),
	}
	segW := float32(288)
	if w < 680 {
		heading60(c, "桌面组件库", x, y, 18, t.text, w)
		label60(c, "选择外观和组件，添加后可在桌面右键调整大小。", x, y+30, 12, t.secondary, 400, w)
		sw := min(w, float32(300))
		segmented60(c, &t, tabLabels, x, y+56, sw, 36, tab, func(idx int) {
			a.setWidgetLibraryTab(idx)
			a.Scroll[PageWidgets].Y = 0
		})
		y += 110
	} else {
		titleW := w - segW - 16
		heading60(c, "桌面组件库", x, y, 18, t.text, titleW)
		label60(c, "选择外观和组件，添加后可在桌面右键调整大小。", x, y+30, 12, t.secondary, 400, titleW)
		segmented60(c, &t, tabLabels, x+w-segW, y+6, segW, 36, tab, func(idx int) {
			a.setWidgetLibraryTab(idx)
			a.Scroll[PageWidgets].Y = 0
		})
		y += 68
	}

	if msg := stateString(a.State, "", "desktopWidgetError"); msg != "" {
		label60(c, msg, x, y, 12, t.red, 400, w)
		y += 32
	}

	if tab == widgetTabActive {
		if placedCount == 0 {
			card60(c, &t, x, y, w, 148, themes.RadiusCard60)
			heading60(c, "还没有摆放桌面组件", x+24, y+24, 15, t.text, w-48)
			label60(c, "前往组件库挑选喜欢的组件，添加后可在这里统一管理尺寸、材质与显示状态。", x+24, y+52, 12, t.secondary, 400, w-48)
			Button60(c, &t, "前往组件库添加", x+24, y+92, 148, 36, "前往组件库添加", "", 0, true, func() {
				a.setWidgetLibraryTab(widgetTabGallery)
				a.Scroll[PageWidgets].Y = 0
			}).Key("wl-goto-gallery")
			return y + 148
		}
		return a.widgetRows(c, p, x, y, w)
	}

	y = a.widgetLibraryPanel(c, p, x, y, w) + 16

	entries := a.widgetLibraryEntries()
	selectedKind, hasSelection := a.widgetLibrarySelectedKind(entries)
	cardCount := len(entries)
	for _, entry := range entries {
		if entry.kind == "clock" {
			cardCount++
		}
	}
	title := "选择组件 · " + itoa(cardCount)
	if hasSelection {
		title += " · 已选 " + widgetKindLabel(selectedKind)
	}
	columns := 2
	if w < 852 {
		columns = 1
	}
	cw := desktop.Grid{Width: w, Gap: 20, Columns: uint32(columns)}.Resolve().Width
	cardH := float32(266)
	accent, stageColor := t.blue, t.inset
	if len(entries) == 0 {
		// Empty search/category state: no card and no add target, never a hidden kind.
		heading60(c, title, x, y, 14, t.text, w)
		card60(c, &t, x, y+28, w, 92, themes.RadiusCard60)
		heading60(c, "没有匹配的组件", x+24, y+48, 14, t.text, w-48)
		hint := "清空搜索或切换分类以继续选择；不会自动添加任何组件。"
		if q := strings.TrimSpace(a.widgetLibraryState().query); q != "" {
			if len(q) > 48 {
				q = q[:48] + "…"
			}
			hint = fmt.Sprintf("没有组件匹配「%s」；清空搜索或切换分类后重试，不会自动添加组件。", q)
		}
		label60(c, hint, x+24, y+73, 12, t.secondary, 400, w-48)
		return y + 132
	}

	if w >= 600 {
		heading60(c, title, x, y, 14, t.text, w-210)
		label60(c, "标有「示例」的内容只用于预览。", x+w-200, y+2, 12, t.secondary, 400, 200)
	} else {
		Label(c, "标有「示例」的内容只用于预览。", x, y+26, 11, t.secondary, false, w)
		y += 58
		type galleryCard struct {
			widgetLibraryEntry
			size string
		}
		cards := make([]galleryCard, 0, cardCount)
		overrideSize := a.widgetLibraryValue("_sizeOverride", "") == "1"
		chosenSize := a.widgetLibrarySize()
		for _, entry := range entries {
			sz := widgetKindDefaultSize(entry.kind)
			if overrideSize {
				sz = resolvedWidgetSize(entry.kind, chosenSize)
			}
			cards = append(cards, galleryCard{entry, sz})
		}
		if cardCount > len(entries) && !overrideSize {
			cards = append(cards, galleryCard{widgetLibraryEntry{"clock", "时钟"}, "medium"})
		}
		for i, entry := range cards {
			xx, yy := x+float32(i%columns)*(cw+20), y+float32(i/columns)*(cardH+20)
			if yy+cardH < a.scrollY() || yy > a.scrollY()+float32(clipH) {
				continue
			}
			selected := hasSelection && entry.kind == selectedKind && resolvedWidgetSize(entry.kind, a.widgetSizeOf(entry.kind)) == entry.size
			ui.Box(c).Absolute().Left(xx).Top(yy).Width(cw).Height(cardH).Radius(18).
				Background(Col(t.card)).Border(1, AlphaCol(t.text, 0.1)).IgnoreInput(true)
			// The preview stage is the explicit selection target; it keeps native proportions.
			size := entry.size
			dims := widgetDims(size)
			scale := float32(1)
			if v := (cw - 48) / float32(dims[0]); v < scale {
				scale = v
			}
			if v := float32(176) / float32(dims[1]); v < scale {
				scale = v
			}
			stage := ui.ButtonBase(c).Key("select-" + entry.kind + ":" + size).Absolute().Left(xx + 12).Top(yy + 12).
				Width(cw - 24).Height(184).Radius(14).Background(Col(stageColor)).Cursor(ui.CursorPointer)
			if selected {
				stage.Border(2, Col(accent))
			}
			if stage.Clicked() {
				a.setWidgetLibrarySelection(entry.kind)
				a.setWidgetSize(entry.kind, size)
				a.setWidgetLibraryValue("_defaultSize", size)
			}
			detail := fmt.Sprintf("%d × %d DIP", int(dims[0]), int(dims[1]))
			stage.Children(func() {
				if a.nativeWidgetPreview(c, entry.kind, size, (cw-24-float32(dims[0])*scale)/2, (184-float32(dims[1])*scale)/2, float32(dims[0])*scale, float32(dims[1])*scale) {
					detail += " · 示例"
				}
			})
			Label(c, entry.label, xx+16, yy+209, 13, t.text, true, cw-138)
			Label(c, detail, xx+16, yy+231, 11, t.secondary, false, cw-138)
			add := ui.ButtonBase(c).Key("add-" + entry.kind + size + "Original").Label("添加到桌面").Absolute().
				Left(xx + cw - 116).Top(yy + 215).Width(100).Height(30).Radius(15).Cursor(ui.CursorPointer)
			if !a.widgetLibraryCanAdd(true) {
				add.Disabled(true).Opacity(0.45)
			}
			color := accent
			if add.Pressed() {
				color = 0x0064E1
			} else if add.Hovered() {
				color = 0x007AFF
			}
			add.Background(Col(color)).Children(func() {
				CenteredText(c, "添加到桌面", 0, 0, 100, 30, 13, 0xFFFFFF, true).IgnoreInput(true)
			})
			if add.Clicked() && a.widgetLibraryCanAdd(true) {
				a.setWidgetLibrarySelection(entry.kind)
				a.setWidgetSize(entry.kind, size)
				a.command("widgetAdd", map[string]any{
					"kind": entry.kind, "size": size, "style": "original",
					"scale": 1.25, "material": a.widgetLibraryMaterial(), "opacity": a.widgetLibraryOpacity(),
				})
			}
		}
		y += float32((len(cards)+columns-1)/columns)*(cardH+20) + 12
	}
	y += 28
	type galleryCard struct {
		widgetLibraryEntry
		size string
	}
	cards := make([]galleryCard, 0, cardCount)
	overrideSize := a.widgetLibraryValue("_sizeOverride", "") == "1"
	chosenSize := a.widgetLibrarySize()
	for _, entry := range entries {
		sz := widgetKindDefaultSize(entry.kind)
		if overrideSize {
			sz = chosenSize
		}
		cards = append(cards, galleryCard{entry, sz})
	}
	if cardCount > len(entries) && !overrideSize {
		cards = append(cards, galleryCard{widgetLibraryEntry{"clock", "时钟"}, "medium"})
	}
	for i, entry := range cards {
		xx, yy := x+float32(i%columns)*(cw+20), y+float32(i/columns)*(cardH+20)
		if yy+cardH < a.scrollY() || yy > a.scrollY()+float32(clipH) {
			continue
		}
		selected := hasSelection && entry.kind == selectedKind && a.widgetSizeOf(entry.kind) == entry.size
		card60(c, &t, xx, yy, cw, cardH, themes.RadiusCard60).IgnoreInput(true)
		// The preview stage is the explicit selection target; it keeps native proportions.
		size := entry.size
		dims := widgetDims(size)
		scale := float32(1)
		if v := (cw - 48) / float32(dims[0]); v < scale {
			scale = v
		}
		if v := float32(176) / float32(dims[1]); v < scale {
			scale = v
		}
		stage := ui.ButtonBase(c).Key("select-" + entry.kind + ":" + size).Absolute().Left(xx + 12).Top(yy + 12).
			Width(cw - 24).Height(184).Radius(themes.RadiusControl60).Background(Col(stageColor)).Cursor(ui.CursorPointer)
		if selected {
			stage.Border(2, Col(accent))
		}
		if stage.Clicked() {
			a.setWidgetLibrarySelection(entry.kind)
			a.setWidgetSize(entry.kind, size)
			a.setWidgetLibraryValue("_defaultSize", size)
		}
		detail := fmt.Sprintf("%d × %d DIP", int(dims[0]), int(dims[1]))
		stage.Children(func() {
			if a.nativeWidgetPreview(c, entry.kind, size, (cw-24-float32(dims[0])*scale)/2, (184-float32(dims[1])*scale)/2, float32(dims[0])*scale, float32(dims[1])*scale) {
				detail += " · 示例"
			}
		})
		heading60(c, entry.label, xx+16, yy+209, 13, t.text, cw-138)
		label60(c, detail, xx+16, yy+231, 12, t.secondary, 400, cw-138)
		entryKind, entrySize := entry.kind, size
		Button60(c, &t, "添加到桌面", xx+cw-116, yy+215, 100, 30, "添加到桌面", "", 0, a.widgetLibraryCanAdd(true), func() {
			a.setWidgetLibrarySelection(entryKind)
			a.setWidgetSize(entryKind, entrySize)
			a.command("widgetAdd", map[string]any{
				"kind": entryKind, "size": entrySize, "style": "original",
				"scale": 1.25, "material": a.widgetLibraryMaterial(), "opacity": a.widgetLibraryOpacity(),
			})
		}).Key("add-" + entryKind + entrySize + "Original")
	}
	return y + float32((len(cards)+columns-1)/columns)*(cardH+20) + 12
}
