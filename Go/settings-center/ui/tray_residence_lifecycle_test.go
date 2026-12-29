package ui

import (
	"context"
	"os"
	"path/filepath"
	"sync"
	"testing"
	"time"

	"github.com/egoist/mygo"
)

func TestHiddenCenterGatesRebuildsAndFlushesOnceOnVisible(t *testing.T) {
	app := &App{
		Win:           &mygo.Window{},
		ShowCenter:    func() {},
		centerVisible: false,
	}
	st := app.signals()
	initialRev := st.rev.Peek()

	// 隐藏态下连续推送 100 次快照与定时重建回调，不应递增响应式信号，仅置位脏标记。
	for i := 0; i < 100; i++ {
		app.ApplyPacket(map[string]any{"title": "Track", "isPlaying": true}, true, "")
		app.requestRebuild()
	}
	if st.rev.Peek() != initialRev {
		t.Fatalf("hidden center must not rebuild UI tree: rev=%d want=%d", st.rev.Peek(), initialRev)
	}
	if !app.dirtyWhileHidden {
		t.Fatal("expected dirtyWhileHidden to be set while hidden")
	}

	// 恢复可见后应精确触发一次重建并清零脏标记。
	app.SetCenterVisible(true)
	if app.dirtyWhileHidden {
		t.Fatal("expected dirtyWhileHidden to be cleared after SetCenterVisible(true)")
	}
	if st.rev.Peek() != initialRev+1 {
		t.Fatalf("expected exactly 1 rebuild on visibility restore: rev=%d want=%d", st.rev.Peek(), initialRev+1)
	}
}

func TestReleaseCenterCachesClearsAndLazilyRebuildsGlobalBitmaps(t *testing.T) {
	app := &App{}

	// 触发三处全局位图缓存加载。
	sponsors := sponsorBitmaps()
	if sponsors[0] == nil || sponsors[1] == nil {
		t.Fatal("expected sponsorBitmaps to load both QR bitmaps")
	}
	logos := quotaLogos()
	if len(logos) == 0 {
		t.Fatal("expected quotaLogos to load provider brand icons")
	}
	backdrop := getStageBackdrop60(false)
	if backdrop == nil || backdrop.sharp == nil || backdrop.blur == nil || backdrop.smoke == nil {
		t.Fatal("expected stageBackdropCache to load 3 layers")
	}

	// 触发空闲回收，三处全局缓存均必须彻底清空。
	app.ReleaseCenterCaches()

	sponsorBitmapsMu.Lock()
	sponsorCleared := !sponsorBitmapsLoaded && sponsorBitmapsCached[0] == nil && sponsorBitmapsCached[1] == nil
	sponsorBitmapsMu.Unlock()
	if !sponsorCleared {
		t.Fatal("ReleaseCenterCaches must clear sponsorBitmaps")
	}

	quotaLogosMu.Lock()
	logosCleared := !quotaLogosLoaded && quotaLogosCached == nil
	quotaLogosMu.Unlock()
	if !logosCleared {
		t.Fatal("ReleaseCenterCaches must clear quotaLogos")
	}

	stageBackdropMu.Lock()
	stageCleared := stageBackdropCache[0] == nil && stageBackdropCache[1] == nil
	stageBackdropMu.Unlock()
	if !stageCleared {
		t.Fatal("ReleaseCenterCaches must clear stageBackdropCache")
	}

	// 并发再次访问必须安全按需懒加载重建。
	var wg sync.WaitGroup
	for i := 0; i < 4; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			sp := sponsorBitmaps()
			if sp[0] == nil || sp[1] == nil {
				t.Errorf("concurrent sponsorBitmaps reload returned nil")
			}
			lg := quotaLogos()
			if len(lg) == 0 {
				t.Errorf("concurrent quotaLogos reload returned empty map")
			}
			bd := getStageBackdrop60(false)
			if bd == nil || bd.sharp == nil {
				t.Errorf("concurrent getStageBackdrop60 reload returned nil")
			}
		}()
	}
	wg.Wait()
	app.ReleaseCenterCaches()
}

func TestDisableQuotaExtensionAndShutdownCancelLoginAndCleanupTempDir(t *testing.T) {
	t.Run("disabling quota extension cancels active browser login and cleans temp profile", func(t *testing.T) {
		tmpProfile := filepath.Join(t.TempDir(), "DotIsle-provider-signin-test")
		if err := os.MkdirAll(tmpProfile, 0o700); err != nil {
			t.Fatal(err)
		}

		ctx, cancel := context.WithTimeout(context.Background(), 10*time.Minute)
		defer cancel()

		app := &App{
			Connected: true,
			State: map[string]any{
				"desktopWidgets": []any{},
				"settings": map[string]any{
					"ExtensionQuotaEnabled": false,
				},
			},
			quotaSources: quotaSourcePanel{
				open:   true,
				busy:   true,
				cancel: cancel,
			},
		}
		app.setQuotaLoginCancel(cancel)

		cleaned := make(chan struct{})
		app.startAsync(func() {
			defer close(cleaned)
			<-ctx.Done()
			_ = os.RemoveAll(tmpProfile)
		})

		if app.CanIdleExit() {
			t.Fatal("CanIdleExit must be false while async login goroutine is running")
		}

		app.syncExtensionPages()

		select {
		case <-cleaned:
		case <-time.After(time.Second):
			t.Fatal("disabling quota extension did not cancel in-flight login context")
		}
		if ctx.Err() != context.Canceled {
			t.Fatalf("expected context.Canceled, got %v", ctx.Err())
		}
		if _, err := os.Stat(tmpProfile); !os.IsNotExist(err) {
			t.Fatalf("temp profile dir was not removed: %v", err)
		}
		if app.quotaSources.cancel != nil || app.quotaSources.busy {
			t.Fatalf("quotaSources was not cleanly reset: %+v", app.quotaSources)
		}
		// 等待 startAsync 退出回落 asyncRequests，验证 CanIdleExit 恢复可退出。
		deadline := time.Now().Add(time.Second)
		for time.Now().Before(deadline) && app.asyncRequests.Load() != 0 {
			time.Sleep(5 * time.Millisecond)
		}
		if !app.CanIdleExit() {
			t.Fatal("expected CanIdleExit() to recover to true after login cancellation")
		}
	})

	t.Run("CancelQuotaLogin is idempotent and safe from shutdown goroutines", func(t *testing.T) {
		ctx, cancel := context.WithCancel(context.Background())
		app := &App{}
		app.setQuotaLoginCancel(cancel)

		var wg sync.WaitGroup
		for i := 0; i < 6; i++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				app.CancelQuotaLogin()
			}()
		}
		wg.Wait()
		if ctx.Err() != context.Canceled {
			t.Fatalf("expected context.Canceled after CancelQuotaLogin, got %v", ctx.Err())
		}
	})
}
