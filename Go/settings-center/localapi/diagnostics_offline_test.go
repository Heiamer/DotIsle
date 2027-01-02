package localapi

import (
	"archive/zip"
	"encoding/json"
	"errors"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"runtime"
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

func TestOfflineDiagnosticsPostExportBranchesAndSymlinkGuard(t *testing.T) {
	// 1. 未设置诊断提供器时触发离线兜底，支持 JSON 请求体 {"format":"json"} 及省略参数默认 zip
	dir := t.TempDir()
	srv, err := Start(dir, func(command string, value any) (map[string]any, error) {
		return nil, errors.New("island offline")
	})
	if err != nil {
		t.Fatalf("localapi.Start: %v", err)
	}
	defer srv.Close()

	jsonReq, err := http.NewRequest(
		http.MethodPost,
		"http://"+srv.address+"/api/v1/diagnostics/export",
		strings.NewReader(`{"format":"json"}`),
	)
	if err != nil {
		t.Fatalf("new json body request: %v", err)
	}
	jsonReq.Header.Set("Authorization", "Bearer "+srv.token)
	jsonReq.Header.Set("Content-Type", "application/json")
	jsonResp, err := http.DefaultClient.Do(jsonReq)
	if err != nil {
		t.Fatalf("POST json export failed: %v", err)
	}
	defer jsonResp.Body.Close()
	if jsonResp.StatusCode != http.StatusOK {
		t.Fatalf("expected 200 OK for json body export, got %d", jsonResp.StatusCode)
	}
	var jsonPayload struct {
		Success bool   `json:"success"`
		Path    string `json:"path"`
		Format  string `json:"format"`
		Offline bool   `json:"offline"`
	}
	if err := json.NewDecoder(jsonResp.Body).Decode(&jsonPayload); err != nil {
		t.Fatalf("decode json export response: %v", err)
	}
	if !jsonPayload.Success || !jsonPayload.Offline || jsonPayload.Format != "json" || !strings.HasSuffix(jsonPayload.Path, ".json") {
		t.Fatalf("unexpected json export payload: %+v", jsonPayload)
	}

	// 省略 format 参数默认导出 zip
	defReq, _ := http.NewRequest(http.MethodPost, "http://"+srv.address+"/api/v1/diagnostics/export", nil)
	defReq.Header.Set("Authorization", "Bearer "+srv.token)
	defResp, err := http.DefaultClient.Do(defReq)
	if err != nil {
		t.Fatalf("POST default export failed: %v", err)
	}
	defer defResp.Body.Close()
	if defResp.StatusCode != http.StatusOK {
		t.Fatalf("expected 200 OK for default zip export, got %d", defResp.StatusCode)
	}
	var defPayload struct {
		Format string `json:"format"`
		Path   string `json:"path"`
	}
	if err := json.NewDecoder(defResp.Body).Decode(&defPayload); err != nil {
		t.Fatalf("decode default export response: %v", err)
	}
	if defPayload.Format != "zip" || !strings.HasSuffix(defPayload.Path, ".zip") {
		t.Fatalf("expected default zip export, got %+v", defPayload)
	}

	// 2. 空 dataDir 返回 HTTP 500
	emptySrv := &Server{dataDir: "   "}
	rec := httptest.NewRecorder()
	reqEmpty := httptest.NewRequest(http.MethodPost, "/api/v1/diagnostics/export", nil)
	emptySrv.serveDiagnosticsExportToFile(rec, reqEmpty)
	if rec.Code != http.StatusInternalServerError {
		t.Fatalf("expected 500 for empty dataDir, got %d", rec.Code)
	}

	// 3. Diagnostics 目录为符号链接时返回 HTTP 500
	symDir := t.TempDir()
	realTarget := filepath.Join(symDir, "real_diag")
	if err := os.MkdirAll(realTarget, 0o755); err != nil {
		t.Fatalf("mkdir real_diag: %v", err)
	}
	if err := os.Symlink(realTarget, filepath.Join(symDir, "Diagnostics")); err != nil {
		if runtime.GOOS == "windows" {
			t.Skipf("symlink creation requires elevated privilege on Windows: %v", err)
		}
		t.Fatalf("symlink Diagnostics dir: %v", err)
	}
	symSrv := &Server{dataDir: symDir}
	symRec := httptest.NewRecorder()
	symReq := httptest.NewRequest(http.MethodPost, "/api/v1/diagnostics/export?format=json", nil)
	symSrv.serveDiagnosticsExportToFile(symRec, symReq)
	if symRec.Code != http.StatusInternalServerError {
		t.Fatalf("expected 500 when Diagnostics dir is symlink, got %d", symRec.Code)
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

func TestOfflineDiagnosticsConcurrentZipExportIsolation(t *testing.T) {
	dir := t.TempDir()
	fixedNow := time.Date(2026, 12, 29, 6, 5, 42, 0, time.UTC)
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
			Now:        fixedNow,
			Offline:    true,
		})
	})

	const concurrency = 16
	paths := make([]string, concurrency)
	client := &http.Client{Timeout: 5 * time.Second}
	startGate := make(chan struct{})
	var wg sync.WaitGroup

	for i := 0; i < concurrency; i++ {
		wg.Add(1)
		go func(idx int) {
			defer wg.Done()
			<-startGate
			req, err := http.NewRequest(http.MethodPost, "http://"+srv.address+"/api/v1/diagnostics/export?format=zip", nil)
			if err != nil {
				t.Errorf("worker %d new request: %v", idx, err)
				return
			}
			req.Header.Set("Authorization", "Bearer "+srv.token)
			resp, err := client.Do(req)
			if err != nil {
				t.Errorf("worker %d POST export failed: %v", idx, err)
				return
			}
			defer resp.Body.Close()
			if resp.StatusCode != http.StatusOK {
				t.Errorf("worker %d status=%d, want 200", idx, resp.StatusCode)
				return
			}
			var payload struct {
				Success bool   `json:"success"`
				Path    string `json:"path"`
				Format  string `json:"format"`
				Offline bool   `json:"offline"`
			}
			if err := json.NewDecoder(resp.Body).Decode(&payload); err != nil {
				t.Errorf("worker %d decode response: %v", idx, err)
				return
			}
			if !payload.Success || !payload.Offline || payload.Format != "zip" || !strings.HasSuffix(payload.Path, ".zip") {
				t.Errorf("worker %d unexpected payload: %+v", idx, payload)
				return
			}
			paths[idx] = payload.Path
		}(i)
	}
	close(startGate)
	wg.Wait()

	if dialCalls.Load() != 0 {
		t.Fatalf("offline zip export unexpectedly invoked native bridge %d times", dialCalls.Load())
	}

	seen := make(map[string]struct{}, concurrency)
	for i, p := range paths {
		if p == "" {
			t.Fatalf("worker %d did not return a valid export path", i)
		}
		if _, dup := seen[p]; dup {
			t.Fatalf("concurrent POST /api/v1/diagnostics/export?format=zip returned duplicate path %q", p)
		}
		seen[p] = struct{}{}
		zr, err := zip.OpenReader(p)
		if err != nil {
			t.Fatalf("worker %d exported invalid zip %q: %v", i, p, err)
		}
		if len(zr.File) != 6 {
			_ = zr.Close()
			t.Fatalf("worker %d zip %q has %d files, want 6", i, p, len(zr.File))
		}
		if err := zr.Close(); err != nil {
			t.Fatalf("worker %d close zip %q: %v", i, p, err)
		}
	}

	entries, err := os.ReadDir(filepath.Join(dir, "Diagnostics"))
	if err != nil {
		t.Fatalf("readdir Diagnostics: %v", err)
	}
	for _, entry := range entries {
		if strings.HasSuffix(entry.Name(), ".tmp") {
			t.Fatalf("leftover temp file in Diagnostics dir: %s", entry.Name())
		}
	}
}
