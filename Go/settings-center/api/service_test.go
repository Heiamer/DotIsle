package api

import (
	"encoding/json"
	"errors"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

type fakeBridge struct {
	installed bool
	commands  []string
	lastValue any
}

func (b *fakeBridge) request(command string, value any) (map[string]any, error) {
	b.commands = append(b.commands, command)
	b.lastValue = value
	switch command {
	case "state":
		plugins := []any{}
		if b.installed {
			plugins = append(plugins, map[string]any{"id": pluginID, "enabled": true})
		}
		return map[string]any{"plugins": plugins}, nil
	case "pluginInstall":
		b.installed = true
	case "pluginRemove":
		b.installed = false
	}
	return map[string]any{"success": true}, nil
}

func newTestService(t *testing.T) (*Service, *fakeBridge) {
	t.Helper()
	bridge := &fakeBridge{}
	service, err := New(t.TempDir(), bridge.request)
	if err != nil {
		t.Fatal(err)
	}
	service.token = "test-api-token"
	return service, bridge
}

func apiRequest(service *Service, method, path, body string) *httptest.ResponseRecorder {
	request := httptest.NewRequest(method, path, strings.NewReader(body))
	request.Host = "127.0.0.1:12345"
	request.Header.Set("Authorization", "Bearer "+"test-api-token")
	if body != "" {
		request.Header.Set("Content-Type", "application/json")
	}
	response := httptest.NewRecorder()
	service.ServeHTTP(response, request)
	return response
}

func TestDisplayUpsertAndPluginSync(t *testing.T) {
	service, bridge := newTestService(t)
	response := apiRequest(service, http.MethodPost, "/api/v1/display", `{"id":"build","title":"构建中","detail":"42%"}`)
	if response.Code != http.StatusOK {
		t.Fatalf("POST status = %d, body = %s", response.Code, response.Body)
	}
	if !bridge.installed {
		t.Fatal("API display plugin was not installed")
	}

	var state map[string]string
	raw, err := os.ReadFile(filepath.Join(service.plugin, "state.json"))
	if err != nil {
		t.Fatal(err)
	}
	if err := json.Unmarshal(raw, &state); err != nil {
		t.Fatal(err)
	}
	if state["item0Title"] != "构建中" || state["item0Detail"] != "42%" {
		t.Fatalf("plugin state = %#v", state)
	}

	response = apiRequest(service, http.MethodPost, "/api/v1/display", `{"id":"build","title":"已完成"}`)
	if response.Code != http.StatusOK {
		t.Fatalf("update status = %d, body = %s", response.Code, response.Body)
	}
	response = apiRequest(service, http.MethodGet, "/api/v1/status", "")
	var status struct {
		Count int           `json:"count"`
		Items []DisplayItem `json:"items"`
	}
	if err := json.Unmarshal(response.Body.Bytes(), &status); err != nil {
		t.Fatal(err)
	}
	if response.Code != http.StatusOK || status.Count != 1 || len(status.Items) != 1 || status.Items[0].Title != "已完成" {
		t.Fatalf("status = %d, %#v", response.Code, status)
	}
}

func TestDeleteLastDisplayRemovesPluginAndPersists(t *testing.T) {
	service, bridge := newTestService(t)
	response := apiRequest(service, http.MethodPost, "/api/v1/display", `{"id":"task","title":"测试"}`)
	if response.Code != http.StatusOK {
		t.Fatalf("POST status = %d", response.Code)
	}
	response = apiRequest(service, http.MethodDelete, "/api/v1/display/task", "")
	if response.Code != http.StatusOK || bridge.installed {
		t.Fatalf("DELETE status = %d, plugin installed = %t", response.Code, bridge.installed)
	}
	if _, err := os.Stat(service.plugin); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("DELETE left managed plugin directory behind: %v", err)
	}
	response = apiRequest(service, http.MethodGet, "/api/v1/status", "")
	var status struct {
		Items []DisplayItem `json:"items"`
	}
	if err := json.Unmarshal(response.Body.Bytes(), &status); err != nil {
		t.Fatal(err)
	}
	if status.Items == nil || len(status.Items) != 0 {
		t.Fatalf("empty status items = %#v", status.Items)
	}
	reloaded, err := New(service.dataDir, bridge.request)
	if err != nil {
		t.Fatal(err)
	}
	if len(reloaded.items) != 0 {
		t.Fatalf("reloaded items = %#v", reloaded.items)
	}
	response = apiRequest(service, http.MethodPost, "/api/v1/display", `{"id":"task","title":"再次出现"}`)
	if response.Code != http.StatusOK || !bridge.installed {
		t.Fatalf("re-POST status = %d, installed = %t, body = %s", response.Code, bridge.installed, response.Body)
	}
	raw, err := os.ReadFile(filepath.Join(service.plugin, "state.json"))
	if err != nil || !strings.Contains(string(raw), "再次出现") {
		t.Fatalf("recreated plugin state = %s, %v", raw, err)
	}
}

func TestDeleteLastDisplayKeepsUnrelatedPluginFiles(t *testing.T) {
	service, bridge := newTestService(t)
	userDir := filepath.Join(service.dataDir, "user-plugin")
	if err := os.MkdirAll(userDir, 0700); err != nil {
		t.Fatal(err)
	}
	userManifest := filepath.Join(userDir, "manifest.json")
	if err := os.WriteFile(userManifest, []byte(`{"id":"com.example.user"}`), 0600); err != nil {
		t.Fatal(err)
	}
	if response := apiRequest(service, http.MethodPost, "/api/v1/display", `{"id":"task","title":"测试"}`); response.Code != http.StatusOK {
		t.Fatalf("POST status = %d", response.Code)
	}
	extra := filepath.Join(service.plugin, "user-note.txt")
	if err := os.WriteFile(extra, []byte("keep"), 0600); err != nil {
		t.Fatal(err)
	}
	if response := apiRequest(service, http.MethodDelete, "/api/v1/display/task", ""); response.Code != http.StatusOK || bridge.installed {
		t.Fatalf("DELETE status = %d, installed = %t", response.Code, bridge.installed)
	}
	for _, name := range []string{"manifest.json", "state.json"} {
		if _, err := os.Stat(filepath.Join(service.plugin, name)); !errors.Is(err, os.ErrNotExist) {
			t.Fatalf("managed file %s survived cleanup: %v", name, err)
		}
	}
	if raw, err := os.ReadFile(userManifest); err != nil || !strings.Contains(string(raw), "com.example.user") {
		t.Fatalf("user plugin manifest was modified: %s %v", raw, err)
	}
	if raw, err := os.ReadFile(extra); err != nil || string(raw) != "keep" {
		t.Fatalf("unrelated file in managed directory was removed: %s %v", raw, err)
	}
}

func TestDisplayValidationAndCapacity(t *testing.T) {
	service, _ := newTestService(t)
	for _, body := range []string{
		`{"id":"../bad","title":"bad"}`,
		`{"id":"missing-title"}`,
		`{"id":"unknown","title":"bad","extra":true}`,
	} {
		response := apiRequest(service, http.MethodPost, "/api/v1/display", body)
		if response.Code != http.StatusBadRequest {
			t.Errorf("POST %s status = %d", body, response.Code)
		}
	}
	for i := 0; i < maxItems; i++ {
		body := `{"id":"item` + string(rune('0'+i)) + `","title":"valid"}`
		if response := apiRequest(service, http.MethodPost, "/api/v1/display", body); response.Code != http.StatusOK {
			t.Fatalf("item %d status = %d, body = %s", i, response.Code, response.Body)
		}
	}
	response := apiRequest(service, http.MethodPost, "/api/v1/display", `{"id":"fifth","title":"too many"}`)
	if response.Code != http.StatusConflict {
		t.Fatalf("fifth item status = %d", response.Code)
	}
}

func TestAPIRejectsBrowserOriginsAndNonLocalHosts(t *testing.T) {
	service, _ := newTestService(t)
	request := httptest.NewRequest(http.MethodGet, "/api/v1/status", nil)
	request.Host = "127.0.0.1:12345"
	request.Header.Set("Origin", "https://example.com")
	request.Header.Set("Authorization", "Bearer "+"test-api-token")
	response := httptest.NewRecorder()
	service.ServeHTTP(response, request)
	if response.Code != http.StatusForbidden {
		t.Fatalf("origin request status = %d", response.Code)
	}

	request = httptest.NewRequest(http.MethodGet, "/api/v1/status", nil)
	request.Header.Set("Authorization", "Bearer "+"test-api-token")
	request.Host = "attacker.example"
	response = httptest.NewRecorder()
	service.ServeHTTP(response, request)
	if response.Code != http.StatusForbidden {
		t.Fatalf("non-local host status = %d", response.Code)
	}
}

func TestCapabilitiesAndContentType(t *testing.T) {
	service, _ := newTestService(t)
	response := apiRequest(service, http.MethodGet, "/api/v1/capabilities", "")
	var capabilities map[string]any
	if err := json.Unmarshal(response.Body.Bytes(), &capabilities); err != nil {
		t.Fatal(err)
	}
	commands, _ := capabilities["commands"].([]any)
	if response.Code != http.StatusOK || capabilities["apiVersion"] != float64(1) || len(commands) < 70 {
		t.Fatalf("capabilities = %d, %#v", response.Code, capabilities)
	}
	foundPluginInstall := false
	for _, command := range commands {
		foundPluginInstall = foundPluginInstall || command == "pluginInstall"
	}
	if !foundPluginInstall {
		t.Fatal("plugin commands are missing from capabilities")
	}

	request := httptest.NewRequest(http.MethodPost, "/api/v1/display", strings.NewReader(`{"id":"x","title":"test"}`))
	request.Host = "127.0.0.1:12345"
	request.Header.Set("Authorization", "Bearer "+"test-api-token")
	response = httptest.NewRecorder()
	service.ServeHTTP(response, request)
	if response.Code != http.StatusUnsupportedMediaType {
		t.Fatalf("missing content type status = %d", response.Code)
	}
}

func TestAPICommandForwardsAllowedNativeOperations(t *testing.T) {
	service, bridge := newTestService(t)
	request := httptest.NewRequest(http.MethodPost, "/api/v1/commands/todoSave", strings.NewReader(`{"title":"API task","content":"from script"}`))
	request.Host = "127.0.0.1:12345"
	request.Header.Set("Authorization", "Bearer "+"test-api-token")
	request.Header.Set("Content-Type", "application/json")
	response := httptest.NewRecorder()
	service.ServeHTTP(response, request)
	if response.Code != http.StatusOK {
		t.Fatalf("command status = %d, body = %s", response.Code, response.Body)
	}
	if len(bridge.commands) != 1 || bridge.commands[0] != "todoSave" {
		t.Fatalf("forwarded commands = %#v", bridge.commands)
	}
	value, ok := bridge.lastValue.(map[string]any)
	if !ok || value["title"] != "API task" || value["content"] != "from script" {
		t.Fatalf("forwarded value = %#v", bridge.lastValue)
	}
}

func TestAPIRejectsUnauthenticatedAndTransportCommands(t *testing.T) {
	service, bridge := newTestService(t)
	for _, test := range []struct {
		path  string
		token string
		want  int
	}{
		{path: "/api/v1/status", want: http.StatusForbidden},
		{path: "/api/v1/commands/todoSave", token: "wrong", want: http.StatusForbidden},
		{path: "/api/v1/commands/restart", token: "test-api-token", want: http.StatusNotFound},
		{path: "/api/v1/commands/exit", token: "test-api-token", want: http.StatusNotFound},
	} {
		request := httptest.NewRequest(http.MethodPost, test.path, strings.NewReader(`{}`))
		request.Host = "127.0.0.1:12345"
		request.Header.Set("Content-Type", "application/json")
		if test.token != "" {
			request.Header.Set("Authorization", "Bearer "+test.token)
		}
		response := httptest.NewRecorder()
		service.ServeHTTP(response, request)
		if response.Code != test.want {
			t.Errorf("%s status = %d, want %d", test.path, response.Code, test.want)
		}
	}
	if len(bridge.commands) != 0 {
		t.Fatalf("unauthorized or reserved commands reached native pipe: %#v", bridge.commands)
	}
}

func TestStartPublishesEphemeralLoopbackEndpointAndToken(t *testing.T) {
	dataDir := t.TempDir()
	bridge := &fakeBridge{}
	server, err := Start(dataDir, bridge.request)
	if err != nil {
		t.Fatal(err)
	}
	defer func() {
		_ = server.Close()
		_ = os.Remove(DiscoveryPath(dataDir))
	}()
	host, port, err := net.SplitHostPort(server.Addr)
	if err != nil {
		t.Fatal(err)
	}
	if host != loopback || port == "0" {
		t.Fatalf("unexpected API bind address %q", server.Addr)
	}
	var endpoint endpointInfo
	raw, err := os.ReadFile(DiscoveryPath(dataDir))
	if err != nil {
		t.Fatal(err)
	}
	if err := json.Unmarshal(raw, &endpoint); err != nil {
		t.Fatal(err)
	}
	if endpoint.APIVersion != 1 || endpoint.Address != server.Addr || endpoint.Token == "" ||
		endpoint.BaseURL != "http://"+server.Addr {
		t.Fatalf("invalid endpoint discovery file: %#v", endpoint)
	}
	request, err := http.NewRequest(http.MethodGet, endpoint.BaseURL+"/api/v1/capabilities", nil)
	if err != nil {
		t.Fatal(err)
	}
	request.Header.Set("Authorization", "Bearer "+endpoint.Token)
	response, err := http.DefaultClient.Do(request)
	if err != nil {
		t.Fatal(err)
	}
	defer response.Body.Close()
	if response.StatusCode != http.StatusOK {
		t.Fatalf("discovered endpoint status = %d", response.StatusCode)
	}
}
