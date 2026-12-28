package ui

import (
	"image"
	"testing"
	"time"

	mygoui "github.com/egoist/mygo/ui"
)

func TestCanIdleExitPreservesTrayWork(t *testing.T) {
	for _, test := range []struct {
		name   string
		change func(*App)
	}{
		{"visible", func(a *App) { a.centerVisible = true }},
		{"disconnected", func(a *App) { a.Connected = false }},
		{"unknown widgets", func(a *App) { delete(a.State, "desktopWidgets") }},
		{"live widget", func(a *App) { a.State["desktopWidgets"] = []any{map[string]any{"id": "note"}} }},
		{"queued page", func(a *App) { a.State["pendingPage"] = "layout" }},
		{"pending save", func(a *App) { a.asyncRequests.Add(1) }},
		{"todo draft", func(a *App) { a.todoDialog = true }},
		{"update review", func(a *App) { a.updateNotes = &updateNotes{} }},
		{"reminder draft", func(a *App) { a.reminderFields[0] = leafEditField{seeded: true, text: "10", lastNative: "5"} }},
		{"layout draft", func(a *App) { a.musicEditor = &musicEditor{Baseline: layoutJSON(musicLayout{Enabled: true})} }},
	} {
		t.Run(test.name, func(t *testing.T) {
			a := &App{Connected: true, State: map[string]any{"desktopWidgets": []any{}}}
			if !a.CanIdleExit() {
				t.Fatal("idle center without work must be releasable")
			}
			test.change(a)
			if a.CanIdleExit() {
				t.Fatal("center can exit while work is still active")
			}
		})
	}
}

func TestDetachCenterWindowReleasesBitmapCachesAndPreservesDrafts(t *testing.T) {
	savedCover := coverCache
	savedWallpaper := wallpaperCache
	defer func() {
		coverCacheMu.Lock()
		coverCache = savedCover
		coverCacheMu.Unlock()
		wallpaperCache = savedWallpaper
	}()

	dummyImg := image.NewNRGBA(image.Rect(0, 0, 4, 4))
	dummyBmp := mygoui.NewBitmap(dummyImg)

	coverCacheMu.Lock()
	coverCache.path = "C:\\music\\cover.png"
	coverCache.bmp = dummyBmp
	coverCache.frost = dummyBmp
	coverCacheMu.Unlock()

	wallpaperCache.key = "wall|12.00|1200x760"
	wallpaperCache.bmp = dummyBmp
	wallpaperCache.when = time.Now()

	draftLayout := musicLayout{Enabled: true}
	baselineJSON := layoutJSON(musicLayout{Enabled: false})

	a := &App{
		Connected:     true,
		centerVisible: true,
		Page:          PageSettings,
		SettingsTab:   133,
		State:         map[string]any{"desktopWidgets": []any{}},
		widgetLibrary: &widgetLibraryState{
			query:    "clock",
			selected: "clock",
			previews: map[widgetPreviewKey]widgetPreviewResult{
				{kind: "clock", size: "small"}: {bitmap: dummyBmp, at: time.Now()},
			},
			pending: true,
		},
		progressPreview: progressPreviewState{
			key:     progressPreviewKey{Width: 300, Bar: "Normal"},
			bitmap:  dummyBmp,
			loading: true,
		},
		musicEditor: &musicEditor{
			Draft:      draftLayout,
			Baseline:   baselineJSON,
			Preview:    &layoutPreviewFrame{Width: 400, Height: 120, Bitmap: dummyBmp},
			PreviewKey: layoutPreviewKey{Draft: "draft"},
		},
		notificationIcons: notificationIconCache{
			{source: "app.mail", pixels: 64}: {bitmap: dummyBmp, used: time.Now()},
		},
		widgetEditor: &widgetEditorState{
			appFolder: appFolderEditor{
				items:     "App|C:\\app.exe|C:\\icon.png",
				previewed: "App|C:\\app.exe|C:\\icon.png",
				bitmaps:   map[string]*mygoui.Bitmap{"C:\\icon.png": dummyBmp},
			},
		},
	}

	a.DetachCenterWindow()

	coverCacheMu.Lock()
	coverBmp, coverFrost, coverPath := coverCache.bmp, coverCache.frost, coverCache.path
	coverCacheMu.Unlock()
	if coverBmp != nil || coverFrost != nil || coverPath != "" {
		t.Fatalf("coverCache not cleared on detach: bmp=%v frost=%v path=%q", coverBmp, coverFrost, coverPath)
	}
	if wallpaperCache.bmp != nil || wallpaperCache.key != "" {
		t.Fatalf("wallpaperCache not cleared on detach: bmp=%v key=%q", wallpaperCache.bmp, wallpaperCache.key)
	}
	if a.widgetLibrary.previews != nil || a.widgetLibrary.pending {
		t.Fatalf("widgetLibrary previews not cleared on detach: previews=%v pending=%v", a.widgetLibrary.previews, a.widgetLibrary.pending)
	}
	if a.widgetLibrary.query != "clock" || a.widgetLibrary.selected != "clock" {
		t.Fatalf("widgetLibrary query/selected should be preserved on detach")
	}
	if a.progressPreview.bitmap != nil || a.progressPreview.loading {
		t.Fatalf("progressPreview not cleared on detach: bmp=%v loading=%v", a.progressPreview.bitmap, a.progressPreview.loading)
	}
	if a.musicEditor == nil || a.musicEditor.Preview != nil {
		t.Fatalf("musicEditor preview bitmap not cleared on detach")
	}
	if layoutJSON(a.musicEditor.Draft) == a.musicEditor.Baseline || a.CanIdleExit() {
		t.Fatalf("unsaved musicEditor draft must be preserved across DetachCenterWindow")
	}
	if a.notificationIcons != nil {
		t.Fatalf("notificationIcons not cleared on detach")
	}
	if a.widgetEditor.appFolder.bitmaps != nil || a.widgetEditor.appFolder.previewed != "" {
		t.Fatalf("appFolder preview bitmaps not cleared on detach")
	}
	if a.widgetEditor.appFolder.items != "App|C:\\app.exe|C:\\icon.png" {
		t.Fatalf("appFolder text draft must be preserved on detach")
	}
}

func TestDetachCenterWindowRejectsStaleInFlightPreviewCallback(t *testing.T) {
	dummyImg := image.NewNRGBA(image.Rect(0, 0, 4, 4))
	dummyBmp := mygoui.NewBitmap(dummyImg)

	a := &App{
		Connected:     true,
		centerVisible: true,
		Page:          PageSettings,
		SettingsTab:   133,
		State:         map[string]any{"desktopWidgets": []any{}},
	}
	unblock := make(chan struct{})
	done := make(chan struct{})
	a.onApplyAsync = func(fn func()) {
		fn()
		close(done)
	}

	key := progressPreviewKey{Width: 240, Bar: "Glow"}
	_, started := a.triggerProgressPreviewLoad(&a.progressPreview, key, time.Now(), func(progressPreviewKey) *mygoui.Bitmap {
		<-unblock
		return dummyBmp
	})
	if !started {
		t.Fatal("expected progress preview load to start")
	}

	// Detach while the async fetch is in flight; when it finishes, it must NOT repopulate the cache.
	a.DetachCenterWindow()
	close(unblock)
	<-done

	if a.progressPreview.bitmap != nil {
		t.Fatal("stale in-flight progress preview callback repopulated bitmap after DetachCenterWindow")
	}
}

func TestTrayHiddenSuppressesRefreshAndRequestRebuild(t *testing.T) {
	a := &App{
		Connected:     true,
		centerVisible: false,
		ShowCenter:    func() {},
		State:         map[string]any{"desktopWidgets": []any{}},
	}
	st := a.signals()
	before := st.rev.Peek()

	// 隐藏在托盘时，Refresh() 与直接 requestRebuild() 均不得递增 rev 复活离屏位图。
	a.Refresh()
	a.requestRebuild()
	if got := st.rev.Peek(); got != before {
		t.Fatalf("tray-hidden state bumped rev from %d to %d", before, got)
	}

	// 恢复可见后，BeginCenterVisit() 立即恢复重建。
	a.BeginCenterVisit()
	if got := st.rev.Peek(); got <= before {
		t.Fatalf("BeginCenterVisit did not trigger rebuild: rev=%d before=%d", got, before)
	}
}
