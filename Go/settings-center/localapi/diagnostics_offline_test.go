package localapi

import (
	"encoding/json"
	"errors"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"dotisle/settings/diagnostics"
)

func TestOfflineDiagnosticsPostExport(t *testing.T) {
	dir := t.TempDir()
	crashDir := filepath.Join(dir, "CrashDumps")
	if err := os.MkdirAll(crashDir, 0o755); err != nil {
		t.Fatalf("mkdir CrashDumps: %v", err)
	}
	if err := os.WriteFile(filepath.Join(crashDir, "dotisle-crash-test.dmp"), []byte("MDMP"), 0o600); err != nil {
		t.Fatalf("write dump: %v", err)
	}

	// Simulate completely offline native island bridge.
	srv, err := Start(dir, func(command string, value any) (map[string]any, error) {
		return nil, errors.New("island offline")
	})
	if err != nil {
		t.Fatalf("localapi.Start: %v", err)
	}
	defer srv.Close()

	srv.SetDiagnosticsProvider(func() diagnostics.DiagnosticBundle {
		return diagnostics.BuildBundle(diagnostics.BundleInput{
			AppVersion: "6.0.0",
			DataDir:    dir,
			Offline:    true,
			NativeDiagnostics: map[string]any{
				"crashRecovery": map[string]any{
					"circuitOpen": true,
				},
			},
		})
	})

	req, err := http.NewRequest(http.MethodPost, "http://"+srv.address+"/api/v1/diagnostics/export?format=zip", nil)
	if err != nil {
		t.Fatalf("new request: %v", err)
	}
	req.Header.Set("Authorization", "Bearer "+srv.token)
	resp, err := http.DefaultClient.Do(req)
	if err != nil {
		t.Fatalf("POST /api/v1/diagnostics/export failed: %v", err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		t.Fatalf("expected 200 OK, got %d", resp.StatusCode)
	}
	var payload struct {
		Success        bool   `json:"success"`
		Path           string `json:"path"`
		Format         string `json:"format"`
		Offline        bool   `json:"offline"`
		CrashDumpCount int    `json:"crashDumpCount"`
	}
	if err := json.NewDecoder(resp.Body).Decode(&payload); err != nil {
		t.Fatalf("decode response: %v", err)
	}
	if !payload.Success || !payload.Offline || payload.Format != "zip" || payload.CrashDumpCount != 1 {
		t.Fatalf("unexpected export payload: %+v", payload)
	}
	if !strings.HasPrefix(payload.Path, filepath.Join(dir, "Diagnostics")) {
		t.Fatalf("expected export inside Diagnostics dir, got %q", payload.Path)
	}
	if st, err := os.Stat(payload.Path); err != nil || st.Size() == 0 {
		t.Fatalf("expected written zip file at %q, err=%v", payload.Path, err)
	}

	// Unsupported format must return 400.
	badReq, _ := http.NewRequest(http.MethodPost, "http://"+srv.address+"/api/v1/diagnostics/export?format=tar", nil)
	badReq.Header.Set("Authorization", "Bearer "+srv.token)
	badResp, err := http.DefaultClient.Do(badReq)
	if err != nil {
		t.Fatalf("bad format request failed: %v", err)
	}
	badResp.Body.Close()
	if badResp.StatusCode != http.StatusBadRequest {
		t.Fatalf("expected 400 for bad format, got %d", badResp.StatusCode)
	}

	// Unsupported method must return 405.
	delReq, _ := http.NewRequest(http.MethodDelete, "http://"+srv.address+"/api/v1/diagnostics/export", nil)
	delReq.Header.Set("Authorization", "Bearer "+srv.token)
	delResp, err := http.DefaultClient.Do(delReq)
	if err != nil {
		t.Fatalf("DELETE request failed: %v", err)
	}
	delResp.Body.Close()
	if delResp.StatusCode != http.StatusMethodNotAllowed {
		t.Fatalf("expected 405 for DELETE, got %d", delResp.StatusCode)
	}
}

func TestOfflineDiagnosticsConcurrentEndpointsZeroDial(t *testing.T) {
	dir := t.TempDir()
	var dialCalls atomic.Int32
	srv, err := Start(dir, func(command string, value any) (map[string]any, error) {
		dialCalls.Add(1)
		return nil, errors.New("island offline")
	})
	if err != nil {
		t.Fatalf("localapi.Start: %v", err)
	}
	defer srv.Close()

	srv.SetDiagnosticsProvider(func() diagnostics.DiagnosticBundle {
		return diagnostics.BuildBundle(diagnostics.BundleInput{
			AppVersion: "6.0.0",
			DataDir:    dir,
			Offline:    true,
			NativeDiagnostics: map[string]any{
				"crashRecovery": map[string]any{
					"circuitOpen": true,
				},
			},
		})
	})

	rawEndpoint, err := os.ReadFile(filepath.Join(dir, "api-endpoint.json"))
	if err != nil {
		t.Fatalf("read api-endpoint.json: %v", err)
	}
	var endpoint struct {
		BaseURL string `json:"baseUrl"`
		Token   string `json:"token"`
	}
	if err := json.Unmarshal(rawEndpoint, &endpoint); err != nil {
		t.Fatalf("unmarshal api-endpoint.json: %v", err)
	}
	baseURL := strings.TrimRight(strings.TrimSpace(endpoint.BaseURL), "/")
	if baseURL != "http://"+srv.address || endpoint.Token != srv.token {
		t.Fatalf("unexpected api-endpoint.json payload: %s", string(rawEndpoint))
	}
	if parsedURL, err := url.Parse(baseURL); err != nil || parsedURL.Scheme != "http" || parsedURL.Host == "" {
		t.Fatalf("invalid baseUrl in api-endpoint.json: %q (err=%v)", baseURL, err)
	}

	endpoints := []struct {
		method string
		path   string
	}{
		{http.MethodGet, "/api/v1/diagnostics"},
		{http.MethodGet, "/api/v1/diagnostics/export?format=json"},
		{http.MethodPost, "/api/v1/diagnostics/export?format=zip"},
	}

	client := &http.Client{Timeout: 2 * time.Second}
	var wg sync.WaitGroup
	start := time.Now()
	for i := 0; i < 9; i++ {
		ep := endpoints[i%len(endpoints)]
		wg.Add(1)
		go func(method, path string) {
			defer wg.Done()
			req, err := http.NewRequest(method, baseURL+path, nil)
			if err != nil {
				t.Errorf("new request %s %s: %v", method, path, err)
				return
			}
			req.Header.Set("Authorization", "Bearer "+endpoint.Token)
			resp, err := client.Do(req)
			if err != nil {
				t.Errorf("%s %s failed: %v", method, path, err)
				return
			}
			resp.Body.Close()
			if resp.StatusCode != http.StatusOK {
				t.Errorf("%s %s status=%d, want 200", method, path, resp.StatusCode)
			}
		}(ep.method, ep.path)
	}
	wg.Wait()

	if dialCalls.Load() != 0 {
		t.Fatalf("offline diagnostics unexpectedly invoked native bridge %d times", dialCalls.Load())
	}
	if elapsed := time.Since(start); elapsed > 2*time.Second {
		t.Fatalf("concurrent offline diagnostics took %v, expected immediate response", elapsed)
	}
}
