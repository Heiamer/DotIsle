package ui

import (
	"os"
	"testing"

	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

// Each launch owns a fresh App. Only the test's temporary data directory survives.
func launchNotesCenter(t *testing.T, data, version string) (*App, *ui.Tester) {
	t.Helper()
	RegisterFonts()
	a := newTestApp(t)
	a.Data, a.Shell60, a.centerVisible = data, true, true
	a.State["pendingPage"] = ""
	a.State["bundleVersion"] = version
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
	tt.Frame()
	return a, tt
}

func TestUpdateNotesInstalledDismissal(t *testing.T) {
	for _, action := range []string{"已读更新内容", "关闭更新内容", "Escape", "backdrop"} {
		t.Run(action, func(t *testing.T) {
			data := t.TempDir()
			a, tt := launchNotesCenter(t, data, "v5.6.4")
			if a.updateNotes == nil || !tt.HasText("本次更新") || !tt.HasText("版本 5.6.4") {
				t.Fatal("installed notes did not open on first connection")
			}
			path := a.notesReceiptPath()
			if _, err := os.Stat(path); !os.IsNotExist(err) {
				t.Fatalf("unexpected receipt before dismissal: %v", err)
			}
			switch action {
			case "Escape":
				tt.Key(0, ui.KeyEscape)
			case "backdrop":
				tt.ClickAt(ui.Point{X: 48, Y: 120})
			default:
				if err := tt.Click(action); err != nil {
					t.Fatal(err)
				}
			}
			tt.Frame()
			if a.updateNotes != nil || tt.HasText("本次更新") {
				t.Fatal("installed notes still block the center after dismissal")
			}
			if got := prefs.ReadReleaseNotesReceipt(path).Version; got != "5.6.4" {
				t.Fatalf("installed version receipt = %q", got)
			}
			before, err := os.Stat(path)
			if err != nil {
				t.Fatal(err)
			}
			tt.Key(0, ui.KeyEscape)
			a.Refresh()
			tt.Frame()
			if err := tt.Click("功能中心"); err != nil || a.Page != PageModules60 {
				t.Fatalf("home still blocked: page=%d err=%v", a.Page, err)
			}
			if after, err := os.Stat(path); err != nil || !os.SameFile(before, after) || !before.ModTime().Equal(after.ModTime()) {
				t.Fatal("repeated dismissal rewrote the receipt")
			}
			same, tt := launchNotesCenter(t, data, "5.6.4")
			if same.updateNotes != nil || tt.HasText("本次更新") {
				t.Fatal("same version reopened on restart")
			}
			next, tt := launchNotesCenter(t, data, "v5.6.5")
			if next.updateNotes == nil || !tt.HasText("本次更新") || !tt.HasText("版本 5.6.5") {
				t.Fatal("next installed version did not show its own notes")
			}
			if got := prefs.ReadReleaseNotesReceipt(path).Version; got != "5.6.4" {
				t.Fatalf("opening the next version advanced the receipt to %q", got)
			}
		})
	}
}

func TestUpdateNotesReviewDismissal(t *testing.T) {
	a, tt := launchNotesCenter(t, t.TempDir(), "")
	a.updateNotes = &updateNotes{channel: "stable", version: "5.6.5", paragraphs: []string{"更新说明样例"}}
	a.updateDownloading = true
	a.Refresh()
	tt.Frame()
	tt.Key(0, ui.KeyEscape)
	tt.Frame()
	if a.updateNotes == nil || !tt.HasText("更新说明样例") {
		t.Fatal("Escape dismissed a pending download")
	}
	a.updateDownloading = false
	a.Refresh()
	tt.Frame()
	if err := tt.Click("稍后更新"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if a.updateNotes != nil || tt.HasText("发现新版本") {
		t.Fatal("deferring an update did not close the review")
	}
	if _, err := os.Stat(a.notesReceiptPath()); !os.IsNotExist(err) {
		t.Fatalf("review must not write an installed-version receipt: %v", err)
	}
}
