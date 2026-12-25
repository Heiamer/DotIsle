package main

import (
	"os"
	"path/filepath"
	"sync"
	"sync/atomic"
	"testing"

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
