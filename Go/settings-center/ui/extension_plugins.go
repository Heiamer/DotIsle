package ui

import (
	"dotisle/settings/island"
	"github.com/egoist/mygo/ui"
)

const extensionFooterHeight = float32(67)

func (a *App) extensionFooter(c *ui.Context, t *tokens60, x, y, w float32) {
	rule60(c, t, x, y, w)
	if len(a.plugins()) == 0 {
		label60(c, "选择包含 manifest.json 的插件文件夹", x, y+23, 12, t.secondary, 400, w-150)
	} else {
		Button60(c, t, "插件视图", x, y+13, 110, 38, "插件视图", "", 2, true, func() { a.navigate(PagePlugins) })
	}
	Button60(c, t, "导入插件", x+w-128, y+13, 128, 38, "导入插件", "plus", 0,
		a.Connected && !a.pluginImporting, a.choosePluginFolder)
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

func (a *App) extensionPluginRows(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	if problem := stateString(a.State, "", "pluginError"); problem != "" {
		label60(c, problem, x, y+16, 12, t.red, 500, w)
		y += 32
	}
	entries := a.plugins()
	if len(entries) == 0 {
		return a.pluginCardsSection60(c, t, x, y+16, w)
	}
	y += 18
	heading60(c, "已导入插件", x, y, 14, t.text, w)
	y += 28
	const rowHeight = float32(68)
	height := rowHeight * float32(len(entries))
	card60(c, t, x, y, w, height, 16)
	for index, entry := range entries {
		id := stateString(entry, "", "id")
		name := stateString(entry, id, "name")
		enabled := entry["enabled"] == true
		rowY := y + rowHeight*float32(index)
		if index > 0 {
			rule60(c, t, x+48, rowY, w-64)
		}
		pluginGlyph(c, x+14, rowY+20, 26, t.blue, t.rowActive)
		label60(c, name, x+48, rowY+12, 14, t.text, 600, w-186)
		detail := stateString(entry, id, "description")
		if detail == "" {
			detail = id
		}
		ink := t.secondary
		if problem := stateString(entry, "", "error"); problem != "" {
			detail, ink = problem, t.red
		}
		label60(c, detail, x+48, rowY+34, 12, ink, 400, w-186)
		available := a.Connected || a.onCommand != nil
		Button60(c, t, "移除插件 "+id, x+w-128, rowY+18, 62, 32, "移除", "", 2, available, func() {
			a.command("pluginRemove", map[string]any{"id": id})
		}).Label("移除插件 " + name)
		toggle60(c, t, x+w-56, rowY+22, enabled, func() {
			a.command("pluginEnable", map[string]any{"id": id, "enabled": !enabled})
		}).Label(name + " · " + pluginChoice(enabled, "已启用", "已停用")).Disabled(!available)
	}
	return a.pluginCardsSection60(c, t, x, y+height+18, w)
}

// The three tabs around the tile suggest a module that snaps onto the host.
func pluginGlyph(c *ui.Context, x, y, size float32, blue, bg uint32) {
	ui.Box(c).Absolute().Left(x).Top(y).Width(size).Height(size).Radius(8).Background(Col(bg)).IgnoreInput(true).
		Draw(func(p *ui.Painter, r ui.Rect) {
			cx, cy := r.X+r.W/2, r.Y+r.H/2
			u := r.W / 26
			stroke := 1.35 * u
			p.Stroke(ui.Rect{X: cx - 5*u, Y: cy - 5*u, W: 10 * u, H: 10 * u}, Col(blue), 2.3*u, stroke)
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
