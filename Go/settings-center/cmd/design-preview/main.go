// Isolated native D3D preview of the production 6.0 control center view.
package main

import (
	"encoding/json"
	"flag"
	"log"
	"os"
	"path/filepath"
	"strconv"
	"time"

	"dotisle/settings/prefs"
	center "dotisle/settings/ui"
	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
)

func main() {
	audit := flag.String("frame-audit", "", "isolated motion audit: pages or opening")
	log.SetFlags(log.Ldate | log.Ltime | log.Lmicroseconds)
	snapshot := flag.String("snapshot", "", "isolated core JSON fixture")
	flag.Parse()
	data, err := os.MkdirTemp("", "dotisle-design-preview-")
	if err != nil {
		log.Fatal(err)
	}
	defer os.RemoveAll(data)
	os.Setenv("LYRICISLAND_TEST_PIPE", "LyricIsland.Settings.test.design-preview."+strconv.Itoa(os.Getpid()))
	state := map[string]any{"settings": map[string]any{"SettingsTheme": "Light"}, "pendingPage": ""}
	if *snapshot != "" {
		raw, err := os.ReadFile(*snapshot)
		if err != nil {
			log.Fatal(err)
		}
		if err = json.Unmarshal(raw, &state); err != nil {
			log.Fatal(err)
		}
	}
	state["pendingPage"] = ""
	a := &center.App{Shell60: true, Prefs: prefs.Default(), Data: filepath.Clean(data), State: state, Page: center.PageIsland60, SettingsTab: center.TabRoot}
	auditPages := []int{center.PageIsland60, center.PageFocus60, center.PageWidgets, center.PageQuota60, center.PageMail60, center.PageSettings}
	auditStart := time.Time{}
	auditSlot := -1
	mygo.App.WhenReady(func() {
		center.RegisterFonts()
		win := mygo.NewWindow(mygo.WindowOptions{Title: "点屿 · 控制中心预览", Width: center.WindowW60, Height: center.WindowH60, MinWidth: center.WindowW60, MinHeight: center.WindowH60, Frameless: true, Vibrancy: mygo.VibrancyMica, Content: ui.View(func() {
			c := ui.Current()
			if *audit != "" {
				if auditStart.IsZero() {
					auditStart = c.Now()
					log.Printf("audit scene=%s start", *audit)
				}
				elapsed := c.Now().Sub(auditStart)
				slot := int(elapsed / (400 * time.Millisecond))
				if *audit == "pages" && slot != auditSlot && elapsed < 6*time.Second {
					a.Page = auditPages[slot%len(auditPages)]
					log.Printf("audit pages slot=%d page=%d", slot, a.Page)
					auditSlot = slot
				}
				a.View()
				if elapsed < 6*time.Second {
					ui.OnFrame(func(ui.Frame) bool {
						a.Refresh()
						return false
					})
				}
			} else {
				a.View()
			}
		})})
		if err := win.SetIcon(center.AppIcon); err != nil {
			log.Printf("window icon: %v", err)
		}
		a.Win = win
		if os.Getenv("DOTISLE_PREVIEW_OPENING") != "" || *audit == "opening" {
			a.StartSignature()
		}
		win.SetBackgroundColor("transparent")
	})
	if err := mygo.App.Run(); err != nil {
		log.Fatal(err)
	}
}
