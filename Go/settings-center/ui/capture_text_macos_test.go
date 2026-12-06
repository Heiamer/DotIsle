package ui

import (
	"encoding/json"
	"os"
	"path/filepath"
	"testing"

	"github.com/egoist/mygo/ui"
)

// TestTextMacOSDPICaptures renders one page at the DPI scales Windows
// commonly reports, so the text-macOS preset can be compared at 100%,
// 125%, 150% and 200%. Like TestShell60Captures these are offscreen MyGo
// software renders, not native HWND screenshots. It runs only when
// DOTISLE_TEXT_MACOS_DPI names an output directory; each group gets its
// own subdirectory so the same tree works for A/B runs.
func TestTextMacOSDPICaptures(t *testing.T) {
	output := os.Getenv("DOTISLE_TEXT_MACOS_DPI")
	if output == "" {
		t.Skip("text macOS DPI captures requested explicitly")
	}
	group := os.Getenv("DOTISLE_TEXT_MACOS_DPI_GROUP")
	if group == "" {
		group = "capture"
	}
	RegisterFonts()
	dir := filepath.Join(output, group)
	if err := os.MkdirAll(dir, 0755); err != nil {
		t.Fatal(err)
	}
	cover := writeCoverFixture60(t)
	// 120/96 = 1.25, 144/96 = 1.5, 192/96 = 2.
	scales := []struct {
		name  string
		scale float32
	}{{"dpi120", 1.25}, {"dpi144", 1.5}, {"dpi192", 2}}
	manifest := []map[string]any{}
	for _, sc := range scales {
		t.Run(sc.name, func(t *testing.T) {
			a := newTestApp(t)
			a.Shell60 = true
			a.Page = PageOverview60
			installFixture60(a, cover)
			a.ensureIslandDraft60()
			tt := ui.NewTester(a.View, WindowW60, WindowH60)
			tt.SetScale(sc.scale)
			tt.Frame()
			tt.Frame()
			if err := saveCapture60(dir, "overview-"+sc.name, tt.Image(), tt.Texts()); err != nil {
				t.Fatal(err)
			}
			manifest = append(manifest, map[string]any{
				"name": "overview-" + sc.name, "scale": sc.scale,
				"width": WindowW60, "height": WindowH60,
				"renderer": "MyGo software / production App.View",
			})
		})
	}
	meta, _ := json.MarshalIndent(manifest, "", "  ")
	if err := os.WriteFile(filepath.Join(dir, "dpi.json"), meta, 0644); err != nil {
		t.Fatal(err)
	}
}
