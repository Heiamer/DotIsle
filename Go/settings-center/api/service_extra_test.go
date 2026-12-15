package api

import (
	"bufio"
	"bytes"
	"context"
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

type safeBridge struct {
	mu            sync.Mutex
	installed     bool
	disabled      bool
	commands      []string
	lastValue     any
	failState     bool
	failInstall   bool
	failRemove    bool
	failEnable    bool
	rejectInstall bool
	rejectCommand string
	failCommand   string
	replyCommand  string
	reply         map[string]any
	state         map[string]any
	block         chan struct{}
}

func (b *safeBridge) request(command string, value any) (map[string]any, error) {
	return b.requestContext(context.Background(), command, value)
}

func (b *safeBridge) requestContext(ctx context.Context, command string, value any) (map[string]any, error) {
	if b.block != nil {
		select {
		case <-b.block:
		case <-ctx.Done():
			return nil, ctx.Err()
		}
	}
	b.mu.Lock()
	defer b.mu.Unlock()
	b.commands = append(b.commands, command)
	b.lastValue = value
	switch command {
	case "state":
		if b.failState {
			return nil, errors.New("state failed")
		}
		plugins := []any{}
		if b.installed {
			plugins = append(plugins, map[string]any{"id": pluginID, "enabled": !b.disabled})
		}
		state := map[string]any{"plugins": plugins}
		for key, item := range b.state {
			state[key] = item
		}
		return state, nil
	case "pluginInstall":
		if b.failInstall {
			return nil, errors.New("install failed")
		}
		if b.rejectInstall {
			return map[string]any{"success": false, "message": "rejected"}, nil
		}
		b.installed = true
		b.disabled = false
		return map[string]any{"success": true}, nil
	case "pluginRemove":
		if b.failRemove {
			return nil, errors.New("remove failed")
		}
		b.installed = false
		return map[string]any{"success": true}, nil
	case "pluginEnable":
		if b.failEnable {
			return nil, errors.New("enable failed")
		}
		b.disabled = false
		return map[string]any{"success": true}, nil
	}
	if b.failCommand == command {
		return nil, errors.New("command failed")
	}
	if b.rejectCommand == command {
		return map[string]any{"success": false, "message": "command rejected"}, nil
	}
	if b.replyCommand == command {
		return b.reply, nil
	}
	return map[string]any{"success": true}, nil
}

func (b *safeBridge) snapshotCommands() []string {
	b.mu.Lock()
	defer b.mu.Unlock()
	return append([]string(nil), b.commands...)
}

func newSafeService(t *testing.T, bridge *safeBridge) *Service {
	t.Helper()
	service, err := New(t.TempDir(), bridge.request)
	if err != nil {
		t.Fatal(err)
	}
	service.token = "test-api-token"
	return service
}

func requestWithHeaders(service *Service, method, path, body string, headers map[string]string) *httptest.ResponseRecorder {
	request := httptest.NewRequest(method, path, strings.NewReader(body))
	request.Host = "127.0.0.1:12345"
	if body != "" {
		request.Header.Set("Content-Type", "application/json")
	}
	for key, value := range headers {
		request.Header.Set(key, value)
	}
	response := httptest.NewRecorder()
	service.ServeHTTP(response, request)
	return response
}

func authHeader(token string) map[string]string {
	return map[string]string{"Authorization": "Bearer " + token}
}

func TestDisplayRequestTooLargeReturns413(t *testing.T) {
	service, _ := newSafeServiceWithBridge(t)
	bodies := []string{
		`{"id":"big","title":"` + strings.Repeat("a", maxBodyBytes+100) + `"}`,
		`{"id":"space","title":"ok"}` + strings.Repeat(" ", maxBodyBytes+100),
	}
	for _, body := range bodies {
		response := requestWithHeaders(service, http.MethodPost, "/api/v1/display", body, authHeader("test-api-token"))
		if response.Code != http.StatusRequestEntityTooLarge {
			t.Fatalf("oversized display body status = %d, body = %s", response.Code, response.Body)
		}
	}
	response := requestWithHeaders(service, http.MethodGet, "/api/v1/status", "", authHeader("test-api-token"))
	var status struct {
		Count int `json:"count"`
	}
	if err := json.Unmarshal(response.Body.Bytes(), &status); err != nil || status.Count != 0 {
		t.Fatalf("oversized display request changed status: %d %s", response.Code, response.Body)
	}
}

func newSafeServiceWithBridge(t *testing.T) (*Service, *safeBridge) {
	t.Helper()
	bridge := &safeBridge{}
	return newSafeService(t, bridge), bridge
}

func TestCommandErrorMapping(t *testing.T) {
	service, bridge := newSafeServiceWithBridge(t)
	bridge.rejectCommand = "toggleVisibility"
	response := requestWithHeaders(service, http.MethodPost, "/api/v1/commands/toggleVisibility", `{}`, authHeader("test-api-token"))
	if response.Code != http.StatusUnprocessableEntity {
		t.Fatalf("rejected command status = %d, body = %s", response.Code, response.Body)
	}
	var reply map[string]any
	if err := json.Unmarshal(response.Body.Bytes(), &reply); err != nil || reply["success"] != false {
		t.Fatalf("rejected command reply = %s", response.Body)
	}

	bridge.rejectCommand = ""
	bridge.failCommand = "toggleVisibility"
	response = requestWithHeaders(service, http.MethodPost, "/api/v1/commands/toggleVisibility", `{}`, authHeader("test-api-token"))
	if response.Code != http.StatusServiceUnavailable {
		t.Fatalf("failed command status = %d, body = %s", response.Code, response.Body)
	}

	bridge.failCommand = ""
	response = requestWithHeaders(service, http.MethodPost, "/api/v1/commands/toggleVisibility", strings.Repeat(" ", maxCommandBody+1), authHeader("test-api-token"))
	if response.Code != http.StatusRequestEntityTooLarge {
		t.Fatalf("oversized command status = %d, body = %s", response.Code, response.Body)
	}
	response = requestWithHeaders(service, http.MethodPost, "/api/v1/commands/toggleVisibility", `{bad`, authHeader("test-api-token"))
	if response.Code != http.StatusBadRequest {
		t.Fatalf("invalid command JSON status = %d", response.Code)
	}
	response = requestWithHeaders(service, http.MethodPost, "/api/v1/commands/toggleVisibility", `{} {}`, authHeader("test-api-token"))
	if response.Code != http.StatusBadRequest {
		t.Fatalf("trailing command JSON status = %d", response.Code)
	}
	noContentType := httptest.NewRequest(http.MethodPost, "/api/v1/commands/toggleVisibility", strings.NewReader(`{}`))
	noContentType.Host = "127.0.0.1:12345"
	noContentType.Header.Set("Authorization", "Bearer test-api-token")
	noContentTypeRecorder := httptest.NewRecorder()
	service.ServeHTTP(noContentTypeRecorder, noContentType)
	if noContentTypeRecorder.Code != http.StatusUnsupportedMediaType {
		t.Fatalf("missing command content type status = %d", noContentTypeRecorder.Code)
	}

	noBridge, err := New(t.TempDir(), nil)
	if err != nil {
		t.Fatal(err)
	}
	noBridge.token = "test-api-token"
	response = requestWithHeaders(noBridge, http.MethodPost, "/api/v1/commands/toggleVisibility", `{}`, authHeader("test-api-token"))
	if response.Code != http.StatusServiceUnavailable {
		t.Fatalf("nil bridge command status = %d", response.Code)
	}
	response = requestWithHeaders(noBridge, http.MethodGet, "/api/v1/state", "", authHeader("test-api-token"))
	if response.Code != http.StatusServiceUnavailable {
		t.Fatalf("nil bridge state status = %d", response.Code)
	}

	bridge.state = map[string]any{"version": "5.6.0", "plugins": []any{}}
	response = requestWithHeaders(service, http.MethodGet, "/api/v1/state", "", authHeader("test-api-token"))
	if response.Code != http.StatusOK {
		t.Fatalf("state status = %d, body = %s", response.Code, response.Body)
	}
	var state map[string]any
	if err := json.Unmarshal(response.Body.Bytes(), &state); err != nil || state["version"] != "5.6.0" {
		t.Fatalf("state body = %s", response.Body)
	}
	bridge.failState = true
	response = requestWithHeaders(service, http.MethodGet, "/api/v1/state", "", authHeader("test-api-token"))
	if response.Code != http.StatusServiceUnavailable {
		t.Fatalf("failed state status = %d", response.Code)
	}
}

func TestDisplayRollbackOnPluginFailure(t *testing.T) {
	service, bridge := newSafeServiceWithBridge(t)
	bridge.failInstall = true
	response := requestWithHeaders(service, http.MethodPost, "/api/v1/display", `{"id":"build","title":"Build"}`, authHeader("test-api-token"))
	if response.Code != http.StatusServiceUnavailable {
		t.Fatalf("failed plugin install status = %d, body = %s", response.Code, response.Body)
	}
	status := requestWithHeaders(service, http.MethodGet, "/api/v1/status", "", authHeader("test-api-token"))
	var statusBody struct {
		Count int           `json:"count"`
		Items []DisplayItem `json:"items"`
	}
	if err := json.Unmarshal(status.Body.Bytes(), &statusBody); err != nil || statusBody.Count != 0 || len(statusBody.Items) != 0 {
		t.Fatalf("failed display post left an item in memory: %s", status.Body)
	}
	raw, err := os.ReadFile(filepath.Join(service.dataDir, "api-display.json"))
	if err == nil && strings.Contains(string(raw), "build") {
		t.Fatalf("failed display post left item on disk: %s", raw)
	}
	if _, err := os.Stat(filepath.Join(service.plugin, "manifest.json")); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("failed display post left plugin manifest: %v", err)
	}
	if _, err := os.Stat(filepath.Join(service.plugin, "state.json")); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("failed display post left plugin state: %v", err)
	}

	bridge.failInstall = false
	response = requestWithHeaders(service, http.MethodPost, "/api/v1/display", `{"id":"build","title":"Build"}`, authHeader("test-api-token"))
	if response.Code != http.StatusOK {
		t.Fatalf("retry display post status = %d, body = %s", response.Code, response.Body)
	}
	if !bridge.installed {
		t.Fatal("display plugin was not installed on retry")
	}

	bridge.failRemove = true
	response = requestWithHeaders(service, http.MethodDelete, "/api/v1/display/build", "", authHeader("test-api-token"))
	if response.Code != http.StatusServiceUnavailable {
		t.Fatalf("failed plugin remove status = %d, body = %s", response.Code, response.Body)
	}
	status = requestWithHeaders(service, http.MethodGet, "/api/v1/status", "", authHeader("test-api-token"))
	if err := json.Unmarshal(status.Body.Bytes(), &statusBody); err != nil || statusBody.Count != 1 || statusBody.Items[0].ID != "build" {
		t.Fatalf("failed delete changed memory: %s", status.Body)
	}
	stateRaw, err := os.ReadFile(filepath.Join(service.plugin, "state.json"))
	if err != nil || !strings.Contains(string(stateRaw), "Build") {
		t.Fatalf("failed delete changed plugin state: %s %v", stateRaw, err)
	}
	displayRaw, err := os.ReadFile(filepath.Join(service.dataDir, "api-display.json"))
	if err != nil || !strings.Contains(string(displayRaw), "build") {
		t.Fatalf("failed delete changed display file: %s %v", displayRaw, err)
	}
	bridge.failRemove = false
	response = requestWithHeaders(service, http.MethodDelete, "/api/v1/display/build", "", authHeader("test-api-token"))
	if response.Code != http.StatusOK || bridge.installed {
		t.Fatalf("retry delete status = %d, installed = %t", response.Code, bridge.installed)
	}
}

func TestDisplayPersistenceFailureLeavesNoPlaceholder(t *testing.T) {
	service, bridge := newSafeServiceWithBridge(t)
	if err := os.WriteFile(service.plugin, []byte("blocker"), 0600); err != nil {
		t.Fatal(err)
	}
	response := requestWithHeaders(service, http.MethodPost, "/api/v1/display", `{"id":"disk","title":"Disk"}`, authHeader("test-api-token"))
	if response.Code != http.StatusInternalServerError {
		t.Fatalf("persistence failure status = %d, body = %s", response.Code, response.Body)
	}
	status := requestWithHeaders(service, http.MethodGet, "/api/v1/status", "", authHeader("test-api-token"))
	var statusBody struct {
		Count int `json:"count"`
	}
	if err := json.Unmarshal(status.Body.Bytes(), &statusBody); err != nil || statusBody.Count != 0 {
		t.Fatalf("persistence failure left item: %s", status.Body)
	}
	if raw, err := os.ReadFile(filepath.Join(service.dataDir, "api-display.json")); err == nil && strings.Contains(string(raw), "disk") {
		t.Fatalf("persistence failure left display file: %s", raw)
	}
	if len(bridge.snapshotCommands()) != 0 {
		t.Fatalf("persistence failure called bridge: %#v", bridge.snapshotCommands())
	}
	_ = os.Remove(service.plugin)
	response = requestWithHeaders(service, http.MethodPost, "/api/v1/display", `{"id":"disk","title":"Disk"}`, authHeader("test-api-token"))
	if response.Code != http.StatusOK {
		t.Fatalf("retry after persistence failure status = %d, body = %s", response.Code, response.Body)
	}
}

func TestStartupDisplayLoadIsolationAndNormalization(t *testing.T) {
	t.Run("corrupt", func(t *testing.T) {
		dir := t.TempDir()
		writeTestFile(t, filepath.Join(dir, "api-display.json"), `{broken`)
		service, err := New(dir, nil)
		if err != nil {
			t.Fatal(err)
		}
		service.token = "test-api-token"
		if len(service.items) != 0 {
			t.Fatalf("corrupt startup items = %#v", service.items)
		}
		raw, err := os.ReadFile(filepath.Join(dir, "api-display.json"))
		if err != nil || string(bytes.TrimSpace(raw)) != "[]" {
			t.Fatalf("corrupt startup file was not reset: %q %v", raw, err)
		}
		response := requestWithHeaders(service, http.MethodGet, "/api/v1/status", "", authHeader("test-api-token"))
		if response.Code != http.StatusOK {
			t.Fatalf("status after corrupt startup = %d", response.Code)
		}
	})
	t.Run("oversized", func(t *testing.T) {
		dir := t.TempDir()
		writeTestFile(t, filepath.Join(dir, "api-display.json"), "[]"+strings.Repeat(" ", maxBodyBytes+10))
		service, err := New(dir, nil)
		if err != nil || len(service.items) != 0 {
			t.Fatalf("oversized startup = %v %#v", err, service.items)
		}
		raw, _ := os.ReadFile(filepath.Join(dir, "api-display.json"))
		if string(bytes.TrimSpace(raw)) != "[]" {
			t.Fatalf("oversized startup file = %q", raw)
		}
	})
	t.Run("duplicate", func(t *testing.T) {
		dir := t.TempDir()
		writeTestFile(t, filepath.Join(dir, "api-display.json"), `[{"id":"same","title":"A"},{"id":"same","title":"B"}]`)
		service, err := New(dir, nil)
		if err != nil || len(service.items) != 0 {
			t.Fatalf("duplicate startup = %v %#v", err, service.items)
		}
		raw, _ := os.ReadFile(filepath.Join(dir, "api-display.json"))
		if string(bytes.TrimSpace(raw)) != "[]" {
			t.Fatalf("duplicate startup file = %q", raw)
		}
	})
	t.Run("invalid-item", func(t *testing.T) {
		dir := t.TempDir()
		writeTestFile(t, filepath.Join(dir, "api-display.json"), `[{"id":"..","title":"bad"}]`)
		service, err := New(dir, nil)
		if err != nil || len(service.items) != 0 {
			t.Fatalf("invalid startup = %v %#v", err, service.items)
		}
	})
	t.Run("normalize-writeback", func(t *testing.T) {
		dir := t.TempDir()
		writeTestFile(t, filepath.Join(dir, "api-display.json"), `[{"id":" a ","title":"  hi\u0007 ","detail":" d ","updatedAt":"2026-01-01T00:00:00Z"}]`)
		service, err := New(dir, nil)
		if err != nil || len(service.items) != 1 {
			t.Fatalf("normalize startup = %v %#v", err, service.items)
		}
		item := service.items[0]
		if item.ID != "a" || item.Title != "hi" || item.Detail != "d" {
			t.Fatalf("normalized item = %#v", item)
		}
		var written []DisplayItem
		raw, err := os.ReadFile(filepath.Join(dir, "api-display.json"))
		if err != nil || json.Unmarshal(raw, &written) != nil || len(written) != 1 ||
			written[0].ID != "a" || written[0].Title != "hi" || written[0].Detail != "d" {
			t.Fatalf("normalized file = %s %v", raw, err)
		}
		if strings.Contains(string(raw), `" a "`) || strings.Contains(string(raw), `\u0007`) {
			t.Fatalf("normalized file still contains raw values: %s", raw)
		}
	})
	t.Run("missing-updated-at", func(t *testing.T) {
		dir := t.TempDir()
		writeTestFile(t, filepath.Join(dir, "api-display.json"), `[{"id":"b","title":"B"}]`)
		service, err := New(dir, nil)
		if err != nil || len(service.items) != 1 || service.items[0].UpdatedAt.IsZero() {
			t.Fatalf("missing updatedAt startup = %v %#v", err, service.items)
		}
		raw, _ := os.ReadFile(filepath.Join(dir, "api-display.json"))
		if !strings.Contains(string(raw), `"updatedAt"`) || strings.Contains(string(raw), "0001-01-01") {
			t.Fatalf("updatedAt was not normalized: %s", raw)
		}
	})
}

func writeTestFile(t *testing.T, path, content string) {
	t.Helper()
	if err := os.MkdirAll(filepath.Dir(path), 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(path, []byte(content), 0600); err != nil {
		t.Fatal(err)
	}
}

func TestAuthorizationHostOriginAndOrdering(t *testing.T) {
	service, _ := newSafeServiceWithBridge(t)
	for _, scheme := range []string{"Bearer", "bearer", "BeArEr"} {
		response := requestWithHeaders(service, http.MethodGet, "/api/v1/status", "", map[string]string{
			"Authorization": scheme + " test-api-token",
		})
		if response.Code != http.StatusOK {
			t.Errorf("%s scheme status = %d", scheme, response.Code)
		}
	}
	request := httptest.NewRequest(http.MethodGet, "/api/v1/status", nil)
	request.Host = "127.0.0.1:12345"
	request.Header.Add("Authorization", "Bearer test-api-token")
	request.Header.Add("Authorization", "Bearer test-api-token")
	response := httptest.NewRecorder()
	service.ServeHTTP(response, request)
	if response.Code != http.StatusForbidden {
		t.Fatalf("duplicate authorization header status = %d", response.Code)
	}
	request = httptest.NewRequest(http.MethodGet, "/api/v1/status", nil)
	request.Host = "127.0.0.1:12345"
	request.Header.Set("Authorization", "Bearer test-api-token")
	request.Header.Set("Origin", "http://127.0.0.1:12345")
	response = httptest.NewRecorder()
	service.ServeHTTP(response, request)
	if response.Code != http.StatusForbidden || response.Header().Get("Access-Control-Allow-Origin") != "" {
		t.Fatalf("origin request status = %d headers = %v", response.Code, response.Header())
	}

	for _, host := range []string{"127.0.0.1:12345", "localhost:12345", "[::1]:12345", "127.0.0.1"} {
		request = httptest.NewRequest(http.MethodGet, "/api/v1/status", nil)
		request.Host = host
		request.Header.Set("Authorization", "Bearer test-api-token")
		response = httptest.NewRecorder()
		service.ServeHTTP(response, request)
		if response.Code != http.StatusOK {
			t.Errorf("host %q status = %d", host, response.Code)
		}
	}
	for _, host := range []string{"attacker.example", "127.0.0.1.evil", "localhost.evil", "192.168.1.2:12345", ""} {
		request = httptest.NewRequest(http.MethodGet, "/api/v1/status", nil)
		request.Host = host
		request.Header.Set("Authorization", "Bearer test-api-token")
		response = httptest.NewRecorder()
		service.ServeHTTP(response, request)
		if response.Code != http.StatusForbidden {
			t.Errorf("host %q status = %d", host, response.Code)
		}
	}

	// Authentication and Host/Origin checks happen before method or route lookup.
	response = requestWithHeaders(service, http.MethodPost, "/api/v1/status", "", authHeader("test-api-token"))
	if response.Code != http.StatusMethodNotAllowed || response.Header().Get("Allow") != http.MethodGet {
		t.Fatalf("method ordering status = %d allow = %q", response.Code, response.Header().Get("Allow"))
	}
	response = requestWithHeaders(service, http.MethodGet, "/api/v1/unknown", "", nil)
	if response.Code != http.StatusForbidden {
		t.Fatalf("unauthenticated unknown route status = %d", response.Code)
	}
	response = requestWithHeaders(service, http.MethodGet, "/api/v1/unknown", "", authHeader("test-api-token"))
	if response.Code != http.StatusNotFound {
		t.Fatalf("authenticated unknown route status = %d", response.Code)
	}
	response = requestWithHeaders(service, http.MethodPost, "/api/v1/commands/exit", `{}`, authHeader("test-api-token"))
	if response.Code != http.StatusNotFound {
		t.Fatalf("reserved command status = %d", response.Code)
	}
	capabilities := requestWithHeaders(service, http.MethodGet, "/api/v1/capabilities", "", authHeader("test-api-token"))
	if capabilities.Code != http.StatusOK {
		t.Fatalf("capabilities status = %d", capabilities.Code)
	}
	var caps map[string]any
	if err := json.Unmarshal(capabilities.Body.Bytes(), &caps); err != nil {
		t.Fatal(err)
	}
	endpoints, _ := caps["endpoints"].([]any)
	foundWS, foundCollapse := false, false
	for _, endpoint := range endpoints {
		if endpoint == "GET /api/v1/ws" {
			foundWS = true
		}
	}
	commands, _ := caps["commands"].([]any)
	for _, command := range commands {
		if command == "collapse" {
			foundCollapse = true
		}
	}
	if !foundWS || !foundCollapse {
		t.Fatalf("capabilities inconsistent: %#v", caps)
	}
	display, _ := caps["display"].(map[string]any)
	fields, _ := display["fields"].([]any)
	foundUpdatedAt := false
	for _, field := range fields {
		if field == "updatedAt" {
			foundUpdatedAt = true
		}
	}
	if !foundUpdatedAt {
		t.Fatalf("capabilities display fields missing updatedAt: %#v", caps)
	}
}

func TestStartCleansStaleDiscoveryAndShutdownRemovesIt(t *testing.T) {
	dir := t.TempDir()
	stale := endpointInfo{APIVersion: 1, Address: "127.0.0.1:1", BaseURL: "http://127.0.0.1:1", Token: "stale"}
	raw, _ := json.Marshal(stale)
	writeTestFile(t, DiscoveryPath(dir), string(raw))
	bridge := &safeBridge{}
	server, err := Start(dir, bridge.request)
	if err != nil {
		t.Fatal(err)
	}
	var current endpointInfo
	raw, err = os.ReadFile(DiscoveryPath(dir))
	if err != nil || json.Unmarshal(raw, &current) != nil {
		t.Fatalf("discovery read = %v %s", err, raw)
	}
	if current.Token == "stale" || current.Token == "" || current.Address != server.Addr || current.BaseURL != "http://"+server.Addr {
		t.Fatalf("stale discovery not replaced: %#v server=%s", current, server.Addr)
	}
	if err := Shutdown(context.Background(), server); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(DiscoveryPath(dir)); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("discovery still exists after Shutdown: %v", err)
	}
	if err := Shutdown(context.Background(), server); err != nil {
		t.Fatalf("second Shutdown = %v", err)
	}
}

func TestSlowBridgeTimeoutDoesNotBlockStatus(t *testing.T) {
	oldTimeout := bridgeTimeout
	bridgeTimeout = 150 * time.Millisecond
	defer func() { bridgeTimeout = oldTimeout }()

	release := make(chan struct{})
	bridge := &safeBridge{block: release}
	service, err := NewContext(t.TempDir(), bridge.requestContext)
	if err != nil {
		t.Fatal(err)
	}
	service.token = "test-api-token"
	server := httptest.NewServer(service)
	defer server.Close()

	start := time.Now()
	response, err := doHTTP(server.URL, http.MethodGet, "/api/v1/state", "", "test-api-token")
	if err != nil {
		t.Fatal(err)
	}
	io.Copy(io.Discard, response.Body)
	response.Body.Close()
	if response.StatusCode != http.StatusServiceUnavailable || time.Since(start) > 2*time.Second {
		t.Fatalf("slow state status = %d elapsed = %v", response.StatusCode, time.Since(start))
	}

	done := make(chan int, 1)
	go func() {
		response, err := doHTTP(server.URL, http.MethodPost, "/api/v1/display", `{"id":"slow","title":"Slow"}`, "test-api-token")
		if err != nil {
			done <- 0
			return
		}
		io.Copy(io.Discard, response.Body)
		response.Body.Close()
		done <- response.StatusCode
	}()
	time.Sleep(30 * time.Millisecond)
	statusStart := time.Now()
	statusResponse, err := doHTTP(server.URL, http.MethodGet, "/api/v1/status", "", "test-api-token")
	if err != nil {
		t.Fatal(err)
	}
	statusBodyRaw, _ := io.ReadAll(statusResponse.Body)
	statusResponse.Body.Close()
	if statusResponse.StatusCode != http.StatusOK || time.Since(statusStart) > 500*time.Millisecond {
		t.Fatalf("status stalled behind bridge: %d %v", statusResponse.StatusCode, time.Since(statusStart))
	}
	select {
	case code := <-done:
		if code != http.StatusServiceUnavailable {
			t.Fatalf("slow display status = %d", code)
		}
	case <-time.After(2 * time.Second):
		t.Fatal("slow display request did not time out")
	}
	close(release)
	var statusBody struct {
		Count int `json:"count"`
	}
	_ = json.Unmarshal(statusBodyRaw, &statusBody)
	if statusBody.Count != 0 {
		t.Fatalf("timed-out display left an item: %d", statusBody.Count)
	}
}

func doHTTP(baseURL, method, path, body, token string) (*http.Response, error) {
	var reader io.Reader
	if body != "" {
		reader = strings.NewReader(body)
	}
	request, err := http.NewRequest(method, baseURL+path, reader)
	if err != nil {
		return nil, err
	}
	if body != "" {
		request.Header.Set("Content-Type", "application/json")
	}
	request.Header.Set("Authorization", "Bearer "+token)
	return http.DefaultClient.Do(request)
}

func TestConcurrentAPIRequests(t *testing.T) {
	service, bridge := newSafeServiceWithBridge(t)
	server := httptest.NewServer(service)
	defer server.Close()
	client := &http.Client{Timeout: 5 * time.Second}

	var wg sync.WaitGroup
	for worker := 0; worker < 8; worker++ {
		wg.Add(1)
		go func(worker int) {
			defer wg.Done()
			id := fmt.Sprintf("item-%d", worker)
			for round := 0; round < 8; round++ {
				requests := []struct {
					method string
					path   string
					body   string
					codes  []int
				}{
					{http.MethodPost, "/api/v1/display", fmt.Sprintf(`{"id":"%s","title":"T%d"}`, id, round), []int{200, 409}},
					{http.MethodGet, "/api/v1/status", "", []int{200}},
					{http.MethodGet, "/api/v1/capabilities", "", []int{200}},
					{http.MethodPost, "/api/v1/commands/toggleVisibility", `{}`, []int{200}},
					{http.MethodGet, "/api/v1/state", "", []int{200}},
					{http.MethodDelete, "/api/v1/display/" + id, "", []int{200, 404}},
				}
				for _, item := range requests {
					var reader io.Reader
					if item.body != "" {
						reader = strings.NewReader(item.body)
					}
					request, err := http.NewRequest(item.method, server.URL+item.path, reader)
					if err != nil {
						t.Errorf("request: %v", err)
						return
					}
					if item.body != "" {
						request.Header.Set("Content-Type", "application/json")
					}
					request.Header.Set("Authorization", "Bearer test-api-token")
					response, err := client.Do(request)
					if err != nil {
						t.Errorf("do %s %s: %v", item.method, item.path, err)
						return
					}
					io.Copy(io.Discard, response.Body)
					response.Body.Close()
					allowed := false
					for _, code := range item.codes {
						if response.StatusCode == code {
							allowed = true
						}
					}
					if !allowed {
						t.Errorf("%s %s status = %d", item.method, item.path, response.StatusCode)
					}
				}
			}
		}(worker)
	}
	wg.Wait()
	if len(bridge.snapshotCommands()) == 0 {
		t.Fatal("bridge was never called")
	}
}

type wsFrame struct {
	opcode  byte
	payload []byte
}

func dialWebSocket(t *testing.T, serverURL, token string, origin string) (net.Conn, *bufio.Reader) {
	t.Helper()
	parsed, err := url.Parse(serverURL)
	if err != nil {
		t.Fatal(err)
	}
	conn, err := net.DialTimeout("tcp", parsed.Host, 2*time.Second)
	if err != nil {
		t.Fatal(err)
	}
	key := base64.StdEncoding.EncodeToString([]byte("0123456789abcdef"))
	var builder strings.Builder
	builder.WriteString("GET /api/v1/ws HTTP/1.1\r\n")
	builder.WriteString("Host: " + parsed.Host + "\r\n")
	builder.WriteString("Upgrade: websocket\r\n")
	builder.WriteString("Connection: Upgrade\r\n")
	builder.WriteString("Sec-WebSocket-Key: " + key + "\r\n")
	builder.WriteString("Sec-WebSocket-Version: 13\r\n")
	if token != "" {
		builder.WriteString("Authorization: Bearer " + token + "\r\n")
	}
	if origin != "" {
		builder.WriteString("Origin: " + origin + "\r\n")
	}
	builder.WriteString("\r\n")
	if _, err := conn.Write([]byte(builder.String())); err != nil {
		conn.Close()
		t.Fatal(err)
	}
	reader := bufio.NewReader(conn)
	status, err := reader.ReadString('\n')
	if err != nil {
		conn.Close()
		t.Fatal(err)
	}
	if !strings.Contains(status, "101") {
		conn.Close()
		t.Fatalf("websocket handshake status = %q", status)
	}
	for {
		line, err := reader.ReadString('\n')
		if err != nil {
			conn.Close()
			t.Fatal(err)
		}
		if line == "\r\n" {
			break
		}
	}
	return conn, reader
}

func readWSFrame(reader *bufio.Reader) (wsFrame, error) {
	header := make([]byte, 2)
	if _, err := io.ReadFull(reader, header); err != nil {
		return wsFrame{}, err
	}
	frame := wsFrame{opcode: header[0] & 0x0f}
	masked := header[1]&0x80 != 0
	length := int64(header[1] & 0x7f)
	switch length {
	case 126:
		var extended [2]byte
		if _, err := io.ReadFull(reader, extended[:]); err != nil {
			return wsFrame{}, err
		}
		length = int64(binary.BigEndian.Uint16(extended[:]))
	case 127:
		var extended [8]byte
		if _, err := io.ReadFull(reader, extended[:]); err != nil {
			return wsFrame{}, err
		}
		length = int64(binary.BigEndian.Uint64(extended[:]))
	}
	var mask [4]byte
	if masked {
		if _, err := io.ReadFull(reader, mask[:]); err != nil {
			return wsFrame{}, err
		}
	}
	if length < 0 || length > 4<<20 {
		return wsFrame{}, fmt.Errorf("websocket frame too large: %d", length)
	}
	frame.payload = make([]byte, length)
	if _, err := io.ReadFull(reader, frame.payload); err != nil {
		return wsFrame{}, err
	}
	if masked {
		for index := range frame.payload {
			frame.payload[index] ^= mask[index%4]
		}
	}
	return frame, nil
}

func waitWSEvent(t *testing.T, conn net.Conn, reader *bufio.Reader, match func(map[string]any) bool) map[string]any {
	t.Helper()
	deadline := time.Now().Add(3 * time.Second)
	for {
		if err := conn.SetReadDeadline(deadline); err != nil {
			t.Fatal(err)
		}
		frame, err := readWSFrame(reader)
		if err != nil {
			t.Fatalf("waiting for websocket event: %v", err)
		}
		if frame.opcode != 1 {
			continue
		}
		var message map[string]any
		if err := json.Unmarshal(frame.payload, &message); err != nil {
			t.Fatalf("websocket JSON: %v %s", err, frame.payload)
		}
		if match(message) {
			return message
		}
	}
}

func TestWebSocketEventStream(t *testing.T) {
	service, bridge := newSafeServiceWithBridge(t)
	server := httptest.NewServer(service)
	defer server.Close()

	initial := map[string]any{
		"activeComponent": "music",
		"media":           map[string]any{"title": "A", "artist": "Artist", "playing": true},
		"timers":          []any{},
		"plugins":         []any{},
	}
	service.PublishSnapshot(initial)

	// Browser-origin and unauthenticated upgrades are rejected before hijacking.
	for _, origin := range []string{"", "http://127.0.0.1:12345"} {
		conn, err := net.DialTimeout("tcp", strings.TrimPrefix(server.URL, "http://"), 2*time.Second)
		if err != nil {
			t.Fatal(err)
		}
		token := "test-api-token"
		if origin == "" {
			token = ""
		}
		key := base64.StdEncoding.EncodeToString([]byte("0123456789abcdef"))
		request := fmt.Sprintf("GET /api/v1/ws HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n", strings.TrimPrefix(server.URL, "http://"), key)
		if token != "" {
			request += "Authorization: Bearer " + token + "\r\n"
		}
		if origin != "" {
			request += "Origin: " + origin + "\r\n"
		}
		request += "\r\n"
		_, _ = conn.Write([]byte(request))
		status, _ := bufio.NewReader(conn).ReadString('\n')
		conn.Close()
		if !strings.Contains(status, "403") {
			t.Fatalf("rejected websocket origin=%q status = %q", origin, status)
		}
	}

	conn, reader := dialWebSocket(t, server.URL, "test-api-token", "")
	defer conn.Close()
	hello := waitWSEvent(t, conn, reader, func(message map[string]any) bool { return message["type"] == "hello" })
	if hello["apiVersion"] != float64(1) {
		t.Fatalf("hello = %#v", hello)
	}
	events, _ := hello["events"].([]any)
	foundPlayback := false
	for _, event := range events {
		if event == "playback" {
			foundPlayback = true
		}
	}
	if !foundPlayback || hello["state"] == nil {
		t.Fatalf("hello missing events/state: %#v", hello)
	}

	changed := map[string]any{
		"activeComponent": "plugin:demo",
		"media":           map[string]any{"title": "B", "artist": "Artist", "playing": true},
		"timers":          []any{},
		"plugins":         []any{},
	}
	service.PublishSnapshot(changed)
	stateEvent := waitWSEvent(t, conn, reader, func(message map[string]any) bool {
		return message["type"] == "event" && message["event"] == "state"
	})
	categories, _ := stateEvent["categories"].([]any)
	foundPlayback = false
	for _, category := range categories {
		if category == "playback" {
			foundPlayback = true
		}
	}
	if !foundPlayback {
		t.Fatalf("state event missing playback category: %#v", stateEvent)
	}
	playbackEvent := waitWSEvent(t, conn, reader, func(message map[string]any) bool {
		return message["type"] == "event" && message["event"] == "playback"
	})
	data, _ := playbackEvent["data"].(map[string]any)
	media, _ := data["media"].(map[string]any)
	if media["title"] != "B" {
		t.Fatalf("playback event = %#v", playbackEvent)
	}

	// A command emits a command event immediately.
	response, err := doHTTP(server.URL, http.MethodPost, "/api/v1/commands/toggleVisibility", `{}`, "test-api-token")
	if err != nil || response.StatusCode != http.StatusOK {
		t.Fatalf("command request = %v %v", response, err)
	}
	response.Body.Close()
	commandEvent := waitWSEvent(t, conn, reader, func(message map[string]any) bool {
		return message["type"] == "event" && message["event"] == "command"
	})
	commandData, _ := commandEvent["data"].(map[string]any)
	if commandData["command"] != "toggleVisibility" || commandData["success"] != true {
		t.Fatalf("command event = %#v", commandEvent)
	}

	// A display mutation emits display and plugin sync events.
	response, err = doHTTP(server.URL, http.MethodPost, "/api/v1/display", `{"id":"ws","title":"WS"}`, "test-api-token")
	if err != nil || response.StatusCode != http.StatusOK {
		t.Fatalf("display request = %v %v", response, err)
	}
	response.Body.Close()
	displayEvent := waitWSEvent(t, conn, reader, func(message map[string]any) bool {
		return message["type"] == "event" && message["event"] == "display"
	})
	displayData, _ := displayEvent["data"].(map[string]any)
	if displayData["action"] != "upsert" {
		t.Fatalf("display event = %#v", displayEvent)
	}
	pluginEvent := waitWSEvent(t, conn, reader, func(message map[string]any) bool {
		return message["type"] == "event" && message["event"] == "plugins"
	})
	pluginData, _ := pluginEvent["data"].(map[string]any)
	if pluginData["pluginId"] != pluginID {
		t.Fatalf("plugin event = %#v", pluginEvent)
	}
	if len(bridge.snapshotCommands()) == 0 {
		t.Fatal("websocket test did not reach bridge")
	}

	request := httptest.NewRequest(http.MethodPost, "/api/v1/ws", nil)
	request.Host = "127.0.0.1:12345"
	request.Header.Set("Authorization", "Bearer test-api-token")
	recorder := httptest.NewRecorder()
	service.ServeHTTP(recorder, request)
	if recorder.Code != http.StatusMethodNotAllowed || recorder.Header().Get("Allow") != http.MethodGet {
		t.Fatalf("POST ws status = %d allow = %q", recorder.Code, recorder.Header().Get("Allow"))
	}
}
