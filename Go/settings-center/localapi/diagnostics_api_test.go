package localapi

import (
	"archive/zip"
	"bytes"
	"encoding/json"
	"errors"
	"io"
	"net/http"
	"strings"
	"testing"
	"time"

	"dotisle/settings/diagnostics"
)

func TestDiagnosticsEndpointsAndStructured503ConnErr(t *testing.T) {
	dir := t.TempDir()
	bridgeErr := errors.New("pipe timeout waiting for native reply")
	srv, err := Start(dir, func(command string, value any) (map[string]any, error) {
		return nil, bridgeErr
	})
	if err != nil {
		t.Fatal(err)
	}
	defer srv.Close()

	tracker := diagnostics.NewConnStatusTracker()
	tracker.RecordFailure(diagnostics.ClassifyConnError(bridgeErr, "state", "pipe=test", time.Now()))
	ring := diagnostics.NewErrorRingBuffer(8)
	ring.Push(diagnostics.CategoryIPC, "PIPE_TIMEOUT", "timeout token=secret_abc123", "state", "test", time.Now())

	srv.SetDiagnosticsProvider(func() diagnostics.DiagnosticBundle {
		return diagnostics.BuildBundle(diagnostics.BundleInput{
			AppVersion: "5.6.4",
			DataDir:    `C:\Users\TesterPrivate\DotIsle`,
			ConnStatus: tracker.Snapshot(),
			PrefsStatus: diagnostics.PrefsDiagStatus{
				ReadOnly:  true,
				Corrupt:   true,
				LoadError: "corrupt preferences.json",
			},
			ConfigSnapshot: map[string]any{
				"ApiToken": "sk-1234567890abcdefgh",
				"Theme":    "Dark",
			},
			ErrorRing: ring.Snapshot(),
		})
	})

	doGet := func(path string) *http.Response {
		req, err := http.NewRequest(http.MethodGet, "http://"+srv.address+path, nil)
		if err != nil {
			t.Fatal(err)
		}
		req.Header.Set("Authorization", "Bearer "+srv.token)
		resp, err := http.DefaultClient.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		return resp
	}

	// 1. Bridge failure on /api/v1/state must return 503 with structured connErr.
	resp503 := doGet("/api/v1/state")
	defer resp503.Body.Close()
	if resp503.StatusCode != 503 {
		t.Fatalf("expected 503 on bridge failure, got %d", resp503.StatusCode)
	}
	var body503 map[string]any
	if err := json.NewDecoder(resp503.Body).Decode(&body503); err != nil {
		t.Fatal(err)
	}
	connErrObj, ok := body503["connErr"].(map[string]any)
	if !ok || connErrObj["code"] != "PIPE_TIMEOUT" || connErrObj["command"] != "state" {
		t.Fatalf("expected structured connErr in 503 response, got %+v", body503)
	}

	// 2. GET /api/v1/diagnostics returns redacted structured bundle.
	respDiag := doGet("/api/v1/diagnostics")
	defer respDiag.Body.Close()
	if respDiag.StatusCode != 200 {
		t.Fatalf("expected 200 on /api/v1/diagnostics, got %d", respDiag.StatusCode)
	}
	diagBytes, _ := io.ReadAll(respDiag.Body)
	if strings.Contains(string(diagBytes), "sk-1234567890abcdefgh") ||
		strings.Contains(string(diagBytes), "secret_abc123") ||
		strings.Contains(string(diagBytes), "TesterPrivate") {
		t.Fatalf("sensitive data leaked in /api/v1/diagnostics: %s", string(diagBytes))
	}

	// 3. GET /api/v1/diagnostics/export?format=zip returns valid ZIP.
	respZip := doGet("/api/v1/diagnostics/export?format=zip")
	defer respZip.Body.Close()
	if respZip.StatusCode != 200 || !strings.Contains(respZip.Header.Get("Content-Type"), "application/zip") {
		t.Fatalf("unexpected zip export response: status=%d ct=%q", respZip.StatusCode, respZip.Header.Get("Content-Type"))
	}
	zipBytes, _ := io.ReadAll(respZip.Body)
	if _, err := zip.NewReader(bytes.NewReader(zipBytes), int64(len(zipBytes))); err != nil {
		t.Fatalf("exported zip is invalid: %v", err)
	}

	// 4. GET /api/v1/diagnostics/export?format=json returns valid JSON.
	respJSON := doGet("/api/v1/diagnostics/export?format=json")
	defer respJSON.Body.Close()
	if respJSON.StatusCode != 200 || !strings.Contains(respJSON.Header.Get("Content-Type"), "application/json") {
		t.Fatalf("unexpected json export response: status=%d ct=%q", respJSON.StatusCode, respJSON.Header.Get("Content-Type"))
	}

	// 5. Unsupported format returns 400.
	respBad := doGet("/api/v1/diagnostics/export?format=tar")
	defer respBad.Body.Close()
	if respBad.StatusCode != 400 {
		t.Fatalf("expected 400 for unsupported format, got %d", respBad.StatusCode)
	}
}
