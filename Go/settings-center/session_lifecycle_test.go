package main

import (
	"os"
	"path/filepath"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"dotisle/settings/localapi"
)

func TestSessionShutdownQueryAndCancelledEndSession(t *testing.T) {
	dir := t.TempDir()
	endpoint := filepath.Join(dir, "api-endpoint.json")
	if err := os.WriteFile(endpoint, []byte(`{"token":"keep"}`), 0o600); err != nil {
		t.Fatalf("write endpoint: %v", err)
	}

	var apiClosed, hostStopped, mailStopped, appQuit atomic.Int32
	s := &sessionShutdown{
		dataDir:  dir,
		closeAPI: func() { apiClosed.Add(1) },
		stopHost: func() { hostStopped.Add(1) },
		stopMail: func() { mailStopped.Add(1) },
		quitApp:  func() { appQuit.Add(1) },
	}

	if !s.HandleQueryEndSession() {
		t.Fatal("WM_QUERYENDSESSION must return true to avoid blocking Windows shutdown")
	}
	if s.HandleEndSession(false) {
		t.Fatal("WM_ENDSESSION with ending=false must not shut down the resident center")
	}
	if s.HasEnded() {
		t.Fatal("HasEnded must remain false when session end is cancelled")
	}
	if apiClosed.Load() != 0 || hostStopped.Load() != 0 || mailStopped.Load() != 0 || appQuit.Load() != 0 {
		t.Fatal("cancelled WM_ENDSESSION must not invoke cleanup callbacks")
	}
	if _, err := os.Stat(endpoint); err != nil {
		t.Fatalf("cancelled WM_ENDSESSION must preserve api-endpoint.json: %v", err)
	}
}

func TestSessionShutdownClosesLocalAPIAndCleansEndpointIdempotently(t *testing.T) {
	dir := t.TempDir()
	srv, err := localapi.Start(dir, func(command string, value any) (map[string]any, error) {
		return map[string]any{"success": true}, nil
	})
	if err != nil {
		t.Fatalf("start localapi: %v", err)
	}
	defer srv.Close()

	endpoint := filepath.Join(dir, "api-endpoint.json")
	if _, err := os.Stat(endpoint); err != nil {
		t.Fatalf("expected api-endpoint.json to exist after Start: %v", err)
	}

	var closeCount, hostCount, mailCount, quitCount atomic.Int32
	s := &sessionShutdown{
		dataDir: dir,
		closeAPI: func() {
			closeCount.Add(1)
			srv.Close()
		},
		stopHost: func() { hostCount.Add(1) },
		stopMail: func() { mailCount.Add(1) },
		quitApp:  func() { quitCount.Add(1) },
	}

	var wg sync.WaitGroup
	var executed atomic.Int32
	for i := 0; i < 8; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			if s.HandleEndSession(true) {
				executed.Add(1)
			}
		}()
	}
	wg.Wait()

	if executed.Load() != 1 {
		t.Fatalf("expected HandleEndSession(true) to execute exactly once, got %d", executed.Load())
	}
	if !s.HasEnded() {
		t.Fatal("expected HasEnded() == true after WM_ENDSESSION")
	}
	if closeCount.Load() != 1 || hostCount.Load() != 1 || mailCount.Load() != 1 || quitCount.Load() != 1 {
		t.Fatalf("cleanup callbacks must run once each, got api=%d host=%d mail=%d quit=%d",
			closeCount.Load(), hostCount.Load(), mailCount.Load(), quitCount.Load())
	}
	if _, err := os.Stat(endpoint); !os.IsNotExist(err) {
		t.Fatalf("expected api-endpoint.json to be removed on WM_ENDSESSION, stat err=%v", err)
	}
}

func TestSessionShutdownRemovesStaleEndpointWithoutActiveServer(t *testing.T) {
	dir := t.TempDir()
	endpoint := filepath.Join(dir, "api-endpoint.json")
	if err := os.WriteFile(endpoint, []byte(`{"apiVersion":1,"token":"stale"}`), 0o600); err != nil {
		t.Fatalf("write stale endpoint: %v", err)
	}

	s := &sessionShutdown{dataDir: dir}
	if !s.HandleEndSession(true) {
		t.Fatal("expected HandleEndSession(true) to run")
	}
	if _, err := os.Stat(endpoint); !os.IsNotExist(err) {
		t.Fatalf("expected stale api-endpoint.json to be removed, stat err=%v", err)
	}
}

func TestLocalAPILifecyclePreventsRestartAfterCloseAndInFlightRace(t *testing.T) {
	dir := t.TempDir()
	endpoint := filepath.Join(dir, "api-endpoint.json")

	// 1. Publish after Close must never start a new localapi server or recreate api-endpoint.json.
	var starts atomic.Int32
	lc := &localAPILifecycle{
		startFn: func() (localAPIService, error) {
			starts.Add(1)
			return localapi.Start(dir, func(string, any) (map[string]any, error) {
				return map[string]any{"success": true}, nil
			})
		},
	}
	ok, err := lc.Publish(map[string]any{"ok": true}, nil)
	if err != nil || !ok {
		t.Fatalf("initial Publish failed: ok=%v err=%v", ok, err)
	}
	if _, err := os.Stat(endpoint); err != nil {
		t.Fatalf("expected endpoint after initial Publish: %v", err)
	}
	lc.Close()
	if _, err := os.Stat(endpoint); !os.IsNotExist(err) {
		t.Fatalf("expected endpoint removed on Close, err=%v", err)
	}

	ok, err = lc.Publish(map[string]any{"ok": true}, nil)
	if err != nil || ok {
		t.Fatalf("Publish after Close must be ignored: ok=%v err=%v", ok, err)
	}
	if starts.Load() != 1 {
		t.Fatalf("expected localapi.Start to run once, got %d", starts.Load())
	}
	if _, err := os.Stat(endpoint); !os.IsNotExist(err) {
		t.Fatalf("Publish after Close must not recreate api-endpoint.json, err=%v", err)
	}

	// 2. Close racing with an in-flight startFn must immediately close the newly started server.
	dir2 := t.TempDir()
	endpoint2 := filepath.Join(dir2, "api-endpoint.json")
	startedCh := make(chan struct{})
	releaseCh := make(chan struct{})
	lcRace := &localAPILifecycle{
		startFn: func() (localAPIService, error) {
			srv, err := localapi.Start(dir2, func(string, any) (map[string]any, error) {
				return map[string]any{"success": true}, nil
			})
			close(startedCh)
			<-releaseCh
			return srv, err
		},
	}
	var pubOK bool
	var pubErr error
	var wg sync.WaitGroup
	wg.Add(1)
	go func() {
		defer wg.Done()
		pubOK, pubErr = lcRace.Publish(map[string]any{"race": true}, nil)
	}()
	<-startedCh
	lcRace.Close()
	close(releaseCh)
	wg.Wait()

	if pubErr != nil || pubOK {
		t.Fatalf("in-flight Publish racing Close must not publish: ok=%v err=%v", pubOK, pubErr)
	}
	if _, err := os.Stat(endpoint2); !os.IsNotExist(err) {
		t.Fatalf("in-flight localapi server must be closed immediately on Close race, stat err=%v", err)
	}
}

func TestSessionShutdownDispatchesStopMailOnMainThreadWithoutRace(t *testing.T) {
	mainQueue := make(chan func(), 64)
	mainDone := make(chan struct{})

	// 模拟无锁归属于 UI 主线程的邮箱状态；若 HandleEndSession 在独立线程直接调用 stopMail，
	// -race 将立即报错。
	var mailOpen bool
	var mailRevision int
	var events []string
	var mainRunning atomic.Bool
	mainRunning.Store(true)

	go func() {
		defer close(mainDone)
		for fn := range mainQueue {
			fn()
		}
	}()

	var stopMailCalls, quitCalls, cancelBgCalls atomic.Int32
	s := &sessionShutdown{
		dataDir: t.TempDir(),
		cancelBackground: func() {
			cancelBgCalls.Add(1)
		},
		runOnMain: func(fn func()) {
			if !mainRunning.Load() {
				return
			}
			mainQueue <- fn
		},
		stopMail: func() {
			stopMailCalls.Add(1)
			mailOpen = false
			mailRevision = 0
			events = append(events, "stopMail")
		},
		quitApp: func() {
			quitCalls.Add(1)
			events = append(events, "quitApp")
		},
	}

	// 模拟 UI 主线程并发执行邮箱状态更新回调，同时独立 Win32 会话线程触发多次 WM_ENDSESSION。
	var wg sync.WaitGroup
	wg.Add(2)
	go func() {
		defer wg.Done()
		for i := 0; i < 40; i++ {
			done := make(chan struct{})
			mainQueue <- func() {
				mailOpen = !mailOpen
				mailRevision++
				close(done)
			}
			<-done
		}
	}()
	go func() {
		defer wg.Done()
		for i := 0; i < 5; i++ {
			s.HandleEndSession(true)
			time.Sleep(time.Millisecond)
		}
	}()
	wg.Wait()

	// 刷新主线程队列并验证 stopMail 严格先于 quitApp 且仅执行一次。
	close(mainQueue)
	<-mainDone

	if cancelBgCalls.Load() != 1 || stopMailCalls.Load() != 1 || quitCalls.Load() != 1 {
		t.Fatalf("expected idempotent single execution: cancelBg=%d stopMail=%d quit=%d",
			cancelBgCalls.Load(), stopMailCalls.Load(), quitCalls.Load())
	}
	if len(events) != 2 || events[0] != "stopMail" || events[1] != "quitApp" {
		t.Fatalf("expected [stopMail quitApp] in strict order on main thread, got %v", events)
	}
}

func TestSessionShutdownNonBlockingWhenMainLoopNotRunning(t *testing.T) {
	var mainRunning atomic.Bool
	var apiClosed, hostStopped, bgCanceled, mailStopped, appQuit atomic.Int32

	s := &sessionShutdown{
		dataDir:          t.TempDir(),
		closeAPI:         func() { apiClosed.Add(1) },
		stopHost:         func() { hostStopped.Add(1) },
		cancelBackground: func() { bgCanceled.Add(1) },
		runOnMain: func(fn func()) {
			if !mainRunning.Load() {
				return
			}
			fn()
		},
		stopMail: func() { mailStopped.Add(1) },
		quitApp:  func() { appQuit.Add(1) },
	}

	start := time.Now()
	if !s.HandleEndSession(true) {
		t.Fatal("expected HandleEndSession(true) to execute")
	}
	if time.Since(start) > 200*time.Millisecond {
		t.Fatalf("HandleEndSession blocked when main loop was not running: %v", time.Since(start))
	}
	if apiClosed.Load() != 1 || hostStopped.Load() != 1 || bgCanceled.Load() != 1 {
		t.Fatalf("non-UI cleanup must still complete: api=%d host=%d bg=%d",
			apiClosed.Load(), hostStopped.Load(), bgCanceled.Load())
	}
	if mailStopped.Load() != 0 || appQuit.Load() != 0 {
		t.Fatalf("UI-thread cleanup must be skipped without blocking when main loop is inactive: mail=%d quit=%d",
			mailStopped.Load(), appQuit.Load())
	}
}
