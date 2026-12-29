package ui

import (
	"dotisle/settings/i18n"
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
	if len(a.plugins()) == 0 {
		hint := tr(i18n.KeyUiExtensionPlugins0a55658e)
		if !a.Connected {
			hint = tr(i18n.KeyUiExtensionPlugins16b03bb0)
		}
		label60(hint, x, y+(extensionFooterHeight-themes.TypeCaption60.LineHeight)/2, themes.TypeCaption60.Size, t.secondary, themes.TypeCaption60.Weight, w-146).Style(s.Overflow(s.Clip)).Tooltip(hint)
	} else {
		Button60(t, tr(i18n.KeyUiExtensionPlugins2ebb1021), x, top, 110, h, tr(i18n.KeyUiExtensionPlugins2ebb1021), "", ButtonKindSecondary, true, func() { a.navigate(PagePlugins) })
	}
	label := pluginChoice(a.pluginImporting, tr(i18n.KeyUiExtensionPluginsC3ddf132), tr(i18n.KeyUiExtensionPlugins61bcaf9c))
	Button60(t, tr(i18n.KeyUiExtensionPlugins61bcaf9c), x+w-128, top, 128, h, label, "plus", ButtonKindPrimary, a.Connected && !a.pluginImporting, a.choosePluginFolder)
}

func (a *App) choosePluginFolder() {
	if a.Win == nil || a.pluginImporting || !a.Connected {
		return
	}
	folder := openFolderDialog(a.Win.NativeHandle(), tr(i18n.KeyUiExtensionPlugins0a55658e))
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
		a.pushToast(tr(i18n.KeyUiExtensionPlugins3f2af226))
	})
}

func (a *App) extensionPluginRows(t *tokens60, x, y, w float32) float32 {
	y += themes.CardGap60
	if problem := stateString(a.State, "", "pluginError"); problem != "" {
		y = StatusBanner60(t, themes.ToneWarning, "", tr(i18n.KeyUiExtensionPlugins623bc8f6), "", x, y, w, "", nil)
		label60(problem, x, y+4, themes.TypeCaption60.Size, t.red, 500, w).Style(s.Overflow(s.Clip)).Tooltip(problem)
		y += themes.ControlHSM60
	}
	entries := a.plugins()
	if len(entries) == 0 {
		return a.pluginCardsSection60(t, x, y, w)
	}
	y = SectionHeader60(t, tr(i18n.KeyUiExtensionPlugins95e162ad), "", x, y, w)
	const pad, rowH = themes.CardPad60, themes.RowHeight56
	height := rowH * float32(len(entries))
	card60(t, x, y, w, height, themes.RadiusCard60)
	available := a.Connected && !a.pluginImporting
	for i, entry := range entries {
		id := stateString(entry, "", "id")
		name := stateString(entry, id, "name")
		enabled := entry["enabled"] == true
		rowY := y + rowH*float32(i)
		textX, textW := x+pad+34, w-2*pad-34-132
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
			detail, ink = tr(i18n.KeyUiExtensionPlugins3f25a9d9)+problem, t.red
		}
		label60(detail, textX, rowY+28, themes.TypeCaption60.Size, ink, themes.TypeCaption60.Weight, textW).Style(s.Overflow(s.Clip)).Tooltip(detail)
		Button60(t, tr(i18n.KeyUiExtensionPlugins17cb4b77)+id, x+w-pad-118, rowY+(rowH-themes.ControlHSM60)/2, 62, themes.ControlHSM60, tr(i18n.KeyUiCalendarSync2f752c00), "", ButtonKindText, available, func() { a.command("pluginRemove", map[string]any{"id": id}) }).Label(tr(i18n.KeyUiExtensionPlugins17cb4b77) + name)
		toggle60(t, x+w-pad-40, rowY+(rowH-24)/2, enabled, func() {
			if available {
				a.command("pluginEnable", map[string]any{"id": id, "enabled": !enabled})
			}
		}).Label(name + " · " + pluginChoice(enabled, tr(i18n.KeyUiExtensionManagement25d28431), tr(i18n.KeyUiExtensionPlugins6c7dcbb7))).Disabled(!available)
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
