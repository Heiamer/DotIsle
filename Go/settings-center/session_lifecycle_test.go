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
