package ui

import (
	"errors"
	"image"
	"image/color"
	"testing"
	"time"

	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
)

// Use the real async request path, without ever calling a running island.
func TestPreviewRefreshStability(t *testing.T) {
	a := newTestApp(t)
	a.Shell60, a.Connected, a.centerVisible, a.Page = true, true, true, PageIsland60
	a.State["pendingPage"] = ""
	a.State["activeComponent"] = "music"
	a.State["isPlaying"] = true
	a.ensureIslandDraft60()
	st := &a.nativeIslandPreview60
	img := image.NewRGBA(image.Rect(0, 0, 200, 80))
	for y := 0; y < 80; y++ {
		for x := 0; x < 200; x++ {
			img.SetRGBA(x, y, color.RGBA{R: 224, G: 19, B: 107, A: 255})
		}
	}
	st.frame = &layoutPreviewFrame{Width: 200, Height: 80, Bitmap: ui.NewBitmap(img)}
	st.at = time.Now()
	callbacks := make(chan func(), 2)
	a.onApplyAsync = func(fn func()) { callbacks <- fn }
	a.onRequest = func(string, any) (map[string]any, error) { return nil, errors.New("预览超时") }
	// The dummy is only a presence flag for requestIslandPreview60, not a
	// platform window; omit it while running the rest of the view.
	tt := ui.NewTester(a.viewDynamic(func() {
		a.Win = new(mygo.Window)
		defer func() { a.Win = nil }()
		theme := theme60(&a.Palette)
		a.islandPreviewCard60(&theme, 0, 0, 700, 190)
	}), 700, 190)
	tt.Frame()
	for range 12 {
		a.Refresh()
		tt.Frame()
	}
	t.Logf("scheduled timers after refresh burst: %d", tt.Timers())
	if tt.Timers() > 1 {
		t.Error("preview scheduled duplicate timers")
	}
	st.at = time.Now().Add(-5 * time.Second)
	a.Refresh()
	tt.Frame()
	select {
	case apply := <-callbacks:
		apply()
	case <-time.After(3 * time.Second):
		t.Fatal("preview request not dispatched")
	}
	missing := 0
	for range 8 {
		a.Refresh()
		tt.Frame()
		pixel := tt.Image().RGBAAt(350, 105)
		if pixel.R < 190 || pixel.G > 55 || pixel.B < 80 {
			missing++
		}
	}
	t.Logf("missing preview after timeout: %d/8 frames", missing)
	if missing != 0 {
		t.Error("lost the last valid image during a transient failure")
	}
	a.Connected = false
	a.Refresh()
	tt.Frame()
	if st.frame != nil || tt.Image().RGBAAt(350, 105).R == 224 {
		t.Error("disconnected preview kept stale content")
	}
}
