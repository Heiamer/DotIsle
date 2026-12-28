// Central glue for the dialog entries and native pickers: helpers used by the page
// files plus the render hook that shows whichever dialog flag is set.
package ui

import (
	"fmt"
	"maps"
	"slices"
	"strings"
	"time"

	"dotisle/settings/island"
	"github.com/egoist/mygo"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// NUL-terminated double-NUL filter strings for GetOpenFileNameW.
const (
	filterImages    = "图片文件\x00*.png;*.jpg;*.jpeg;*.bmp\x00所有文件\x00*.*\x00\x00"
	filterModuleDLL = "模块 DLL\x00*.dll\x00所有文件\x00*.*\x00\x00"
)

// settingsColorHex reads a settings color key with a fallback.
func (a *App) settingsColorHex(key, def string) string {
	v, _ := a.settings()[key].(string)
	if v == "" {
		return "#" + def
	}
	return v
}

// hexValue normalizes a hex string into the picker's uint32 form.
func hexValue(hex string) uint32 {
	v, ok := parseHexColor(hex)
	if !ok {
		return 0
	}
	return v
}

// pickBackgroundImage opens the image dialog and runs the import flow.
func (a *App) pickBackgroundImage() {
	path := openFileDialog(a.Win.NativeHandle(), "选择背景图片", filterImages, "")
	if path == "" {
		return
	}
	if err := a.importBackground(path); err != nil {
		a.pushToast(fmt.Sprintf("背景导入失败：%v", err))
	}
}

// pickLocalFolder appends one folder to LocalFolders (Action::Paths).
func (a *App) pickLocalFolder() {
	if a.localFoldersPending {
		return
	}
	folder := openFolderDialog(a.Win.NativeHandle(), "选择本地歌词文件夹")
	if folder == "" {
		return
	}
	folders := a.localLyricFolders()
	for _, existing := range folders {
		if strings.EqualFold(existing, folder) {
			return
		}
	}
	a.setLocalLyricFolders(append(append([]string{}, folders...), folder))
}

func (a *App) localLyricFolders() []string {
	switch rows := a.settings()["LocalFolders"].(type) {
	case []any:
		folders := make([]string, 0, len(rows))
		for _, row := range rows {
			if folder, ok := row.(string); ok {
				folders = append(folders, folder)
			}
		}
		return folders
	case []string:
		return slices.Clone(rows)
	default:
		return slices.Clone(a.Prefs.LocalFolders)
	}
}

func (a *App) applyLocalLyricFoldersReply(folders []string, reply map[string]any, err error) {
	a.localFoldersPending = false
	a.applyCommandReply("update", reply, err)
	if err == nil && reply["success"] == true {
		nextState := maps.Clone(a.State)
		if nextState == nil {
			nextState = map[string]any{}
		}
		existingSettings, _ := nextState["settings"].(map[string]any)
		nextSettings := maps.Clone(existingSettings)
		if nextSettings == nil {
			nextSettings = map[string]any{}
		}
		nextSettings["LocalFolders"] = slices.Clone(folders)
		nextState["settings"] = nextSettings
		a.State = nextState
		a.Prefs.LocalFolders = slices.Clone(folders)
		a.savePrefs()
	}
}

func (a *App) setLocalLyricFolders(folders []string) {
	if a.localFoldersPending || a.Win == nil {
		return
	}
	foldersCopy := slices.Clone(folders)
	a.localFoldersPending = true
	a.startAsync(func() {
		reply, err := island.Request("update", map[string]any{"key": "LocalFolders", "value": foldersCopy})
		a.applyAsync(func() {
			a.applyLocalLyricFoldersReply(foldersCopy, reply, err)
		})
	}, func(any) {
		a.localFoldersPending = false
		a.pushToast("保存本地歌词目录时发生内部异常，请重试")
	})
}

// pickModuleDLL stages a replacement module DLL (platform::choose_module flow).
func (a *App) pickModuleDLL(id string) {
	path := openFileDialog(a.Win.NativeHandle(), "选择替换 DLL（"+id+"）", filterModuleDLL, "")
	if path == "" {
		return
	}
	a.command("moduleStage", map[string]any{"id": id, "path": path})
}

// dialogViews renders whichever modal the page layer requested. Call from the root
// after the page content so dialogs paint on top.
func (a *App) dialogViews(w, h float32) {
	if a.gestureTutorial != nil && a.gestureTutorial.mandatory {
		a.gestureTutorialView(w, h)
		return
	}
	if a.wechatWarning != nil {
		a.wechatWarningView(w, h)
		return
	}
	if a.backup.confirmResetOpen {
		a.factoryResetDialog(w, h)
		return
	}
	a.considerInstalledNotes()
	if a.showSponsorDialog {
		a.sponsorDialogView(w, h)
		return
	}
	if a.updateNotes != nil {
		a.updateNotesView(w, h)
		return
	}
	if a.quotaSources.open {
		a.quotaSourcesDialog()
		return
	}
	if a.mailOpen {
		a.mailDialog()
		return
	}
	a.maybePromptCity()
	if a.cityPrompt != nil {
		a.cityPromptView()
		return
	}
	if a.picker != nil {
		a.colorPickerView(w, h)
	}
	if a.showRuleDialog {
		a.ruleDialog(w, h, a.ruleEditID)
	}
	if a.showQuickReminder {
		a.quickReminderDialog(w, h)
	}
	if a.widgetEditor != nil {
		a.widgetEditorView()
	}
	if a.overviewEditor != nil {
		a.overviewEditorView()
	}
	if a.todoDialog {
		a.todoDialogView(w, h)
	}
	if a.fontPicker != nil {
		a.fontPickerView(w, h)
	}
	a.gestureTutorialView(w, h)
}

// StartSignature marks the wordmark cover start (called once on window ready).
func (a *App) StartSignature() {
	a.LoadStartupSettings()
	a.signaturePending = a.signatureEnabled()
	a.Refresh()
}

// toastView draws the transient message in MyGo's overlay lane, with the
// palette's own surface. The default toast paints the theme's inverse colour,
// which showed up as a black block in the light control center after a save.
// The viewport is built even when the message just expired: MyGo keeps a
// toast for four seconds, and handing it back to the default look in that
// last second showed the black block again.
const toastDisplayDuration = 5000 * time.Millisecond

func (a *App) toastView(p *Palette) {
	if a.toast == "" {
		return
	}
	paused := a.toastHovered || a.toastFocused
	if !paused && time.Since(a.toastAt) > toastDisplayDuration {
		a.toast = ""
		return
	}
	t := theme60(p)
	s := &p.Scheme
	msg := a.toast
	if c := ui.Current(); c != nil && !a.toastAnnounced.Equal(a.toastAt) {
		a.toastAnnounced = a.toastAt
		c.Announce(msg)
	}
	// 使用窗口底部居中单条浮动胶囊，支持悬停/聚焦暂停自动关闭，并提供 24×24 可关闭按钮
	pillW := min(float32(500), max(float32(200), textWidth60(msg, 13)+68))
	winW := a.shellW60
	if winW <= 0 {
		winW = ui.Current().Size().Get().Width
	}
	if winW <= 0 {
		winW = 1080
	}
	left := max(float32(16), (winW-pillW)/2)
	ui.Overlay(func() {
		box := ui.Box().Key("dotisle-bottom-toast").Role(ui.RoleStatus).Label(msg).Focusable().Style(
			style.Position(style.Absolute),
			style.Left(left),
			style.Bottom(24),
			style.Width(pillW),
			style.Height(40),
			style.Radius(20),
			style.Background(Col(s.Container)),
			style.BorderWidth(1),
			controlBorder60(&t),
			style.Shadow(style.BoxShadow{X: 0, Y: 6, Blur: 20, Spread: 0, Color: style.RGBA(0, 0, 0, 0.22)}),
		)
		box.OnHover(func(in bool) {
			a.toastHovered = in
			if !in && !a.toastFocused && a.toast != "" {
				a.toastAt = time.Now()
			}
		})
		box.OnFocus(func(in bool) {
			a.toastFocused = in
			if !in && !a.toastHovered && a.toast != "" {
				a.toastAt = time.Now()
			}
		})
		box.Children(func() {
			centered60(msg, 16, 0, pillW-52, 40, 13, s.OnSurface, 500).IgnoreInput(true)
			closeBtn := ui.ButtonBase().Key("dotisle-toast-close").Style(
				style.Position(style.Absolute),
				style.Left(pillW-32),
				style.Top(8),
				style.Width(24),
				style.Height(24),
				style.Radius(12),
				style.Justify(style.Center),
				style.Align(style.Center),
				style.Cursor(style.CursorPointer),
				style.Hover(style.Background(hoverFill60(&t))),
			).Label("关闭提示").Tooltip("关闭提示")
			closeBtn.OnClick(func() {
				a.toast = ""
				a.toastHovered = false
				a.toastFocused = false
				a.requestRebuild()
			})
			closeBtn.Children(func() {
				ui.Icon(Symbol("close")).Style(style.FontSize(12), style.TextColor(Col(t.secondary)))
			})
		})
	})
}

// pushToast records a transient message for the next frame and schedules auto-clear.
func (a *App) pushToast(msg string) {
	now := time.Now()
	a.toast = msg
	a.toastAt = now
	a.toastHovered = false
	a.toastFocused = false
	a.Refresh()
	if msg != "" && a.Win != nil {
		go func(at time.Time) {
			for {
				time.Sleep(toastDisplayDuration + 200*time.Millisecond)
				done := false
				mygo.RunOnMain(func() {
					if a.toast == "" || !a.toastAt.Equal(at) {
						done = true
						return
					}
					if a.toastHovered || a.toastFocused {
						return
					}
					a.toast = ""
					a.Refresh()
					done = true
				})
				if done {
					return
				}
			}
		}(now)
	}
}
