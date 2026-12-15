package api

import (
	"encoding/json"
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
}

func (b *fakeBridge) request(command string, value any) (map[string]any, error) {
	b.commands = append(b.commands, command)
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
	return service, bridge
}

func apiRequest(service *Service, method, path, body string) *httptest.ResponseRecorder {
	request := httptest.NewRequest(method, path, strings.NewReader(body))
	request.Host = "127.0.0.1:17627"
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
	request.Host = "127.0.0.1:17627"
	request.Header.Set("Origin", "https://example.com")
	response := httptest.NewRecorder()
	service.ServeHTTP(response, request)
	if response.Code != http.StatusForbidden {
		t.Fatalf("origin request status = %d", response.Code)
	}

	request = httptest.NewRequest(http.MethodGet, "/api/v1/status", nil)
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
	if response.Code != http.StatusOK || capabilities["apiVersion"] != float64(1) {
		t.Fatalf("capabilities = %d, %#v", response.Code, capabilities)
	}

	request := httptest.NewRequest(http.MethodPost, "/api/v1/display", strings.NewReader(`{"id":"x","title":"test"}`))
	request.Host = "127.0.0.1:17627"
	response = httptest.NewRecorder()
	service.ServeHTTP(response, request)
	if response.Code != http.StatusUnsupportedMediaType {
		t.Fatalf("missing content type status = %d", response.Code)
	}
}
