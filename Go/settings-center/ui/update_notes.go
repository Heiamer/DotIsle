package ui

import (
	"bufio"
	"io"
	"os"
	"path/filepath"
	"strings"

	"dotisle/settings/prefs"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// TODO(mygo 1.0): a ui.ScrollState is made with ui.NewScrollState() and bound with .TrackScroll(state); read its X(), Y(), MaxX() and MaxY(), and scroll with state.ScrollTo(x, y) (math.MaxFloat32 is the end)
type updateNotes struct {
	version, channel, source string
	paragraphs               []string
	scroll                   *ui.ScrollState
}

func normalVersion(version string) string {
	s := strings.TrimSpace(version)
	return strings.TrimPrefix(strings.TrimPrefix(s, "v"), "V")
}

func (a *App) releaseVersion() string {
	return normalVersion(stateString(a.State, stateString(a.State, "", "version"), "bundleVersion"))
}

// Notes are plain text in the native dialog; never execute remote markup or links.
func notesParagraphs(notes string) []string {
	var paragraphs []string
	for _, line := range strings.Split(notes, "\n") {
		line = strings.TrimSpace(line)
		line = strings.TrimLeft(line, "# ")
		line = strings.ReplaceAll(line, "**", "")
		line = strings.ReplaceAll(line, "`", "")
		if strings.HasPrefix(line, "- ") || strings.HasPrefix(line, "* ") {
			line = "• " + line[2:]
		}
		if line != "" {
			paragraphs = append(paragraphs, line)
		}
	}
	return paragraphs
}

// parseBundledReleaseNotes 是纯 Go 更新日志层级解析器：
// 命中目标版本标题时记录起始标题层级 matchedLevel，仅在后续遇到 level <= matchedLevel
// 的另一版本边界标题时终止，完整保留正文内更深层级的 ## / ### 分节标题与内容。
func parseBundledReleaseNotes(content, version string) []string {
	target := normalVersion(version)
	if target == "" || strings.TrimSpace(content) == "" {
		return nil
	}
	scanner := bufio.NewScanner(strings.NewReader(content))
	var section strings.Builder
	matched := false
	matchedLevel := 0
	for scanner.Scan() {
		line := strings.TrimSpace(strings.TrimPrefix(scanner.Text(), "\ufeff"))
		heading := strings.TrimLeft(line, "#")
		level := len(line) - len(heading)
		if level > 0 && (len(heading) == 0 || heading[0] == ' ' || heading[0] == '\t') {
			if matched {
				if level <= matchedLevel {
					break
				}
				section.WriteString(line + "\n")
				if section.Len() > 24*1024 {
					break
				}
				continue
			}
			cleanHeading := strings.TrimSpace(strings.TrimPrefix(strings.TrimSpace(heading), "点屿 DotIsle "))
			first, _, _ := strings.Cut(cleanHeading, " ")
			if normalVersion(first) == target {
				matched = true
				matchedLevel = level
			}
			continue
		}
		if matched {
			section.WriteString(line + "\n")
			if section.Len() > 24*1024 {
				break
			}
		}
	}
	return notesParagraphs(section.String())
}

func bundledNotes(dir, version string) []string {
	for _, name := range []string{"ReleaseNotes.md", "发布说明.md", "CHANGELOG.md"} {
		file, err := os.Open(filepath.Join(dir, name))
		if err != nil {
			continue
		}
		raw, readErr := io.ReadAll(io.LimitReader(file, 256*1024))
		_ = file.Close()
		if readErr != nil {
			continue
		}
		if notes := parseBundledReleaseNotes(string(raw), version); len(notes) != 0 {
			return notes
		}
	}
	return nil
}

func (a *App) notesReceiptPath() string { return filepath.Join(a.Data, "center-release-notes.json") }

func (a *App) considerInstalledNotes() {
	postUpdate := a.State != nil && a.State["postUpdatePending"] == true
	if (!a.centerVisible && !postUpdate) || !a.Connected || a.updateNotes != nil || a.releaseVersion() == "" ||
		a.updateReviewLoading || a.signaturePending || !a.signatureStart.IsZero() || a.paletteOpen || a.navigationOpen || a.overview.manage ||
		a.cityPrompt != nil || a.picker != nil || a.showRuleDialog || a.showQuickReminder || a.widgetEditor != nil || a.overviewEditor != nil || a.todoDialog || a.fontPicker != nil || a.gestureTutorial != nil {
		return
	}
	version := a.releaseVersion()
	if version == a.notesCheckedVersion || a.Data == "" {
		return
	}
	a.notesCheckedVersion = version
	if prefs.ReadReleaseNotesReceipt(a.notesReceiptPath()).Version != version {
		if postUpdate && !a.centerVisible && a.ShowCenter != nil {
			a.ShowCenter()
		}
		a.openInstalledNotes()
	}
}

func (a *App) openInstalledNotes() {
	if version := a.releaseVersion(); version != "" {
		exe, _ := os.Executable()
		a.updateNotes = &updateNotes{version: version, paragraphs: bundledNotes(filepath.Dir(exe), version)}
		a.Refresh()
	}
}

func (a *App) openUpdateReview() {
	if a.updateReviewLoading || a.updateDownloading || a.Win == nil {
		return
	}
	a.updateReviewLoading = true
	a.command("updateReview", nil)
}

func (a *App) dismissUpdateNotes() {
	if a.updateNotes == nil || a.updateDownloading {
		return
	}
	notes := a.updateNotes
	a.updateNotes = nil
	if notes.channel == "" && a.Data != "" {
		if err := prefs.SaveReleaseNotesReceipt(a.notesReceiptPath(), notes.version); err != nil {
			a.pushToast("更新内容已关闭，无法保存已读记录。")
		}
	}
	a.Refresh()
}

func (a *App) skipReviewedUpdate() {
	notes := a.updateNotes
	if notes == nil || notes.channel == "" || a.updateDownloading || !a.Connected {
		return
	}
	// 跳过远端新版本时不写入已安装版本的 center-release-notes.json 回执
	a.updateNotes = nil
	a.command("updateSkip", nil)
	a.pushToast("已跳过版本 " + normalVersion(notes.version))
	a.Refresh()
}

func (a *App) confirmUpdateDownload() {
	notes := a.updateNotes
	if notes == nil || notes.channel == "" || a.updateDownloading || !a.Connected || a.Win == nil {
		return
	}
	a.updateDownloading = true
	a.command("updateDownload", map[string]any{"version": notes.version, "channel": notes.channel})
}

func (a *App) updateNotesView(w, h float32) {
	notes := a.updateNotes
	p := &a.Palette
	s := &p.Scheme
	dw, dh := min(w-48, float32(580)), min(h-56, float32(482))
	// Buttons and native dismissals run after this view has been built.
	// A stale callback must not acknowledge a newer dialog.
	open := ui.NewSignal(true)
	dismiss := func() {
		if a.updateNotes == notes {
			a.dismissUpdateNotes()
		}
	}
	ui.Effect(func() {
		if open.Get() {
			return
		}
		if a.updateDownloading {
			open.Set(true)
			return
		}
		dismiss()
	})
	title, meta := "本次更新", "版本 "+normalVersion(notes.version)
	if notes.channel != "" {
		title = "发现新版本"
		if notes.channel == "beta" {
			meta += "  ·  测试渠道"
		} else {
			meta += "  ·  正式渠道"
		}
		if notes.source != "" {
			meta += "  ·  " + notes.source
		}
	}
	ui.DialogBase(open, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(style.Background(AlphaCol(0, .36)))
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(style.Width(dw)).Style(style.Height(dh)).Label(title)
		overlayStyle(&panel, p)
		panel.Children(func() {
			Label(title, 28, 24, 22, s.OnSurface, true, dw-100)
			Label(meta, 28, 63, 13, s.OnSurfaceVariant, false, dw-56)
			IconButton(p, "关闭更新内容", dw-66, 18, 40, 40, "close", false, !a.updateDownloading, dismiss)
			if notes.scroll == nil {
				notes.scroll = ui.NewScrollState()
			}
			notesScrollSt := notes.scroll
			notesScroller := ui.ScrollView().Scrollbars(false).Key("release-notes-body").Style(style.Position(style.Absolute), style.Left(28), style.Top(103), style.Width(dw-56), style.Height(dh-185)).
				TrackScroll(notesScrollSt).Label("更新内容")
			if a.Win != nil {
				attachSmoothWheel(&notesScroller, notesScrollSt, 2.2)
			}
			notesScroller.Children(func() {
				paragraphs := notes.paragraphs
				if len(paragraphs) == 0 {
					paragraphs = []string{"这个版本没有提供更新说明。"}
				}
				ui.Box().Style(style.Width(dw-72), style.Gap(10)).Children(func() {
					// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
					for _, text := range paragraphs {
						// TODO(mygo 1.0): .Font(textFamily(text)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Font(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
						// TODO(mygo 1.0): .TextColor(Col(s.OnSurface)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
						ui.Text(text).Style(style.Width(dw-72), style.Font(textFamily(text)), style.FontSize(14), style.FixedLineHeight(23), style.TextColor(Col(s.OnSurface)))
					}
				})
			})
			if notes.channel == "" {
				Button(p, "已读更新内容", dw-136, dh-62, 108, 40, "知道了", "", false, true, dismiss)
				return
			}
			Button(p, "跳过此版本", 28, dh-62, 118, 40, "跳过此版本", "", true, !a.updateDownloading && a.Connected, a.skipReviewedUpdate)
			Button(p, "稍后更新", dw-270, dh-62, 102, 40, "稍后", "", true, !a.updateDownloading, dismiss)
			label := "确认下载"
			if a.updateDownloading {
				label = "正在启动…"
			}
			Button(p, "确认下载更新", dw-156, dh-62, 128, 40, label, "", false, !a.updateDownloading && a.Connected, a.confirmUpdateDownload)
		})
	})
}
