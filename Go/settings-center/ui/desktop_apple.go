package ui

import (
	"fmt"
	"strings"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

func (a *App) appleWidgetsGallery(c *ui.Context, x, y, w float32) float32 {
	p := &a.Palette
	t := theme60(p)
	heading60(c, "桌面组件库", x, y, 18, t.text, w)
	label60(c, "选择外观和组件，添加后可在桌面右键调整大小。", x, y+34, 12, t.secondary, 400, w)
	y += 76
	y = a.widgetLibraryPanel(c, p, x, y, w) + 22
	y = a.widgetMaterialShowcase(c, p, x, y, w) + 30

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
	heading60(c, title, x, y, 16, t.text, w)
	columns := 2
	if w < 852 {
		columns = 1
	}
	cw := (w - float32(columns-1)*20) / float32(columns)
	cardH := float32(266)
	accent, stageColor := t.blue, t.inset
	if len(entries) == 0 {
		// Empty search/category state: no card and no add target, never a hidden kind.
		card60(c, &t, x, y+30, w, 92, themes.RadiusCard60)
		heading60(c, "没有匹配的组件", x+24, y+50, 14, t.text, w-48)
		hint := "清空搜索或切换分类以继续选择；不会自动添加任何组件。"
		if q := strings.TrimSpace(a.widgetLibraryState().query); q != "" {
			if len(q) > 48 {
				q = q[:48] + "…"
			}
			hint = fmt.Sprintf("没有中文名称或 kind 键匹配「%s」；清空搜索或切换分类后重试，不会自动添加组件。", q)
		}
		label60(c, hint, x+24, y+75, 12, t.secondary, 400, w-48)
		y += 134
	} else {
		label60(c, "标有「示例」的内容只用于预览。", x, y+26, 12, t.secondary, 400, w)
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
		y += float32((len(cards)+columns-1)/columns)*(cardH+20) + 12
	}
	if msg := stateString(a.State, "", "desktopWidgetError"); msg != "" {
		label60(c, msg, x, y, 12, t.red, 400, w)
		y += 36
	}
	heading60(c, "已摆放组件 · "+itoa(a.widgetCount()), x, y, 18, t.text, w)
	y += 48
	return a.widgetRows(c, p, x, y, w)
}
