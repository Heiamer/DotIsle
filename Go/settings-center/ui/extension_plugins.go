package ui

import (
	"dotisle/settings/island"
	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const extensionFooterHeight = float32(67)

func (a *App) extensionFooter(t *tokens60, x, y, w float32) {
	rule60(t, x, y, w)
	const h = themes.ControlHMD60
	top := y + (extensionFooterHeight-h)/2
	if a.Shell60 || len(a.plugins()) == 0 {
		hint := "选择包含 manifest.json 的插件文件夹"
		if !a.Connected {
			hint = "请启动点屿主程序，连接后即可导入插件。"
		}
		label60(hint, x, y+(extensionFooterHeight-themes.TypeCaption60.LineHeight)/2, themes.TypeCaption60.Size, t.secondary, themes.TypeCaption60.Weight, w-146).Style(s.Overflow(s.Clip)).Tooltip(hint)
	} else {
		Button60(t, "插件视图", x, top, 110, h, "插件视图", "", ButtonKindSecondary, true, func() { a.navigate(PagePlugins) })
	}
	label := pluginChoice(a.pluginImporting, "正在导入", "导入插件")
	Button60(t, "导入插件", x+w-128, top, 128, h, label, "plus", ButtonKindPrimary, a.Connected && !a.pluginImporting, a.choosePluginFolder)
}

func (a *App) choosePluginFolder() {
	if a.Win == nil || a.pluginImporting || !a.Connected {
		return
	}
	folder := openFolderDialog(a.Win.NativeHandle(), "选择包含 manifest.json 的插件文件夹")
	if folder == "" {
		return
	}
	a.pluginImporting = true
	a.startAsync(func() {
		reply, err := island.Request("pluginInstall", map[string]any{"path": folder})
		a.applyAsync(func() {
			a.pluginImporting = false
			a.applyCommandReply("pluginInstall", reply, err)
		})
	}, func(any) {
		a.pluginImporting = false
		a.pushToast("安装插件时发生内部异常，请重试")
	})
}

func (a *App) extensionPluginRows(t *tokens60, x, y, w float32) float32 {
	y += themes.CardGap60
	if problem := stateString(a.State, "", "pluginError"); problem != "" {
		y = StatusBanner60(t, themes.ToneWarning, "", "请检查插件目录和清单后重试。", "", x, y, w, "", nil)
		label60(problem, x, y+4, themes.TypeCaption60.Size, t.red, 500, w).Style(s.Overflow(s.Clip)).Tooltip(problem)
		y += themes.ControlHSM60
	}
	entries := a.plugins()
	if len(entries) == 0 {
		return a.pluginCardsSection60(t, x, y, w)
	}
	y = SectionHeader60(t, "已导入插件", "", x, y, w)
	const pad, rowH = themes.CardPad60, themes.RowHeight56
	height := rowH * float32(len(entries))
	pinW := buttonW60("放到专注页", "")
	deskW := buttonW60("放到桌面", "")
	card60(t, x, y, w, height, themes.RadiusCard60)
	available := a.Connected && !a.pluginImporting
	for i, entry := range entries {
		id := stateString(entry, "", "id")
		name := stateString(entry, id, "name")
		enabled := entry["enabled"] == true
		rowY := y + rowH*float32(i)
		textX, textW := x+pad+34, w-2*pad-34-132
		usable := enabled && stateString(entry, "", "error") == ""
		right := x + w - pad - 126
		place := func(key, text string, width float32, on bool, run func()) {
			Button60(t, key+id, right-width, rowY+(rowH-themes.ControlHSM60)/2, width, themes.ControlHSM60, text, "", ButtonKindSecondary, on, run).Label(key + name)
			right -= width + themes.SpaceSM60
			textW -= width + themes.SpaceSM60
		}
		if a.extensionEnabled(PageWidgets) && len(pluginBlocks(entry, "desktop")) > 0 {
			place("添加插件到桌面 ", "放到桌面", deskW, available && usable && a.widgetCount() < 16, func() {
				a.command("widgetAdd", map[string]any{"kind": "plugin", "size": "large", "config": map[string]any{"pluginId": id, "title": name}})
			})
		}
		if len(pluginBlocks(entry, "overview")) > 0 {
			place("添加插件到专注页 ", "放到专注页", pinW, usable, func() { a.addPluginCard(id) })
		}
		if i > 0 {
			rule60(t, textX, rowY, w-2*pad-34)
		}
		pluginGlyph(x+pad, rowY+(rowH-24)/2, 24, t.blue, t.rowActive)
		label60(name, textX, rowY+7, themes.TypeBodyStrong60.Size, t.text, themes.TypeBodyStrong60.Weight, textW).Style(s.Overflow(s.Clip)).Tooltip(name)
		detail := stateString(entry, id, "description")
		if detail == "" {
			detail = id
		}
		ink := t.secondary
		if problem := stateString(entry, "", "error"); problem != "" {
			detail, ink = "检查插件文件后重试 · "+problem, t.red
		}
		label60(detail, textX, rowY+28, themes.TypeCaption60.Size, ink, themes.TypeCaption60.Weight, textW).Style(s.Overflow(s.Clip)).Tooltip(detail)
		Button60(t, "移除插件 "+id, x+w-pad-118, rowY+(rowH-themes.ControlHSM60)/2, 62, themes.ControlHSM60, "移除", "", ButtonKindText, available, func() { a.command("pluginRemove", map[string]any{"id": id}) }).Label("移除插件 " + name)
		toggle60(t, x+w-pad-40, rowY+(rowH-24)/2, enabled, func() {
			if available {
				a.command("pluginEnable", map[string]any{"id": id, "enabled": !enabled})
			}
		}).Label(name + " · " + pluginChoice(enabled, "已启用", "已停用")).Disabled(!available)
	}
	return a.pluginCardsSection60(t, x, y+height+themes.CardGap60, w)
}

// The three tabs around the tile suggest a module that snaps onto the host.
func pluginGlyph(x, y, size float32, blue, bg uint32) {
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(size), s.Height(size), s.Radius(8), s.Background(Col(bg))).IgnoreInput(true).
		Draw(func(p *ui.Painter, r ui.Rect) {
			cx, cy := r.X+r.W/2, r.Y+r.H/2
			u := r.W / 26
			stroke := 1.35 * u
			p.Border(ui.Rect{X: cx - 5*u, Y: cy - 5*u, W: 10 * u, H: 10 * u}, Col(blue), stroke, 2.3*u)
			var tabs ui.Path
			tabs.MoveTo(cx, cy-5*u)
			tabs.LineTo(cx, cy-8*u)
			tabs.MoveTo(cx-5*u, cy)
			tabs.LineTo(cx-8*u, cy)
			tabs.MoveTo(cx+5*u, cy)
			tabs.LineTo(cx+8*u, cy)
			p.StrokePath(&tabs, stroke, Col(blue))
			p.Fill(ui.Rect{X: cx - 1.4*u, Y: cy - 1.4*u, W: 2.8 * u, H: 2.8 * u}, Col(blue), u)
		})
}
