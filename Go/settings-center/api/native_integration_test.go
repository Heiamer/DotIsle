package api

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"

	"dotisle/settings/island"
)

func findNativeExecutable() string {
	if explicit := os.Getenv("DOTISLE_NATIVE_EXE"); explicit != "" {
		if absolute, err := filepath.Abs(explicit); err == nil {
			if info, err := os.Stat(absolute); err == nil && !info.IsDir() {
				return absolute
			}
		}
	}
	candidates := []string{}
	if _, file, _, ok := runtime.Caller(0); ok {
		root := filepath.Clean(filepath.Join(filepath.Dir(file), "..", "..", ".."))
		candidates = append(candidates,
			filepath.Join(root, "Cpp", "island-core", "build-native", "Release", "LyricIsland.exe"),
			filepath.Join(root, "Cpp", "island-core", "build", "Release", "LyricIsland.exe"),
		)
	}
	if cwd, err := os.Getwd(); err == nil {
		for _, relative := range []string{
			filepath.Join("Cpp", "island-core", "build-native", "Release", "LyricIsland.exe"),
			filepath.Join("..", "..", "..", "Cpp", "island-core", "build-native", "Release", "LyricIsland.exe"),
		} {
			candidates = append(candidates, filepath.Join(cwd, relative))
		}
	}
	for _, candidate := range candidates {
		if info, err := os.Stat(candidate); err == nil && !info.IsDir() {
			return candidate
		}
	}
	return ""
}

func apiJSONCall(client *http.Client, baseURL, token, method, path string, body any) (int, []byte, error) {
	var reader io.Reader
	if body != nil {
		raw, err := json.Marshal(body)
		if err != nil {
			return 0, nil, err
		}
		reader = bytes.NewReader(raw)
	}
	request, err := http.NewRequest(method, baseURL+path, reader)
	if err != nil {
		return 0, nil, err
	}
	if body != nil {
		request.Header.Set("Content-Type", "application/json")
	}
	request.Header.Set("Authorization", "Bearer "+token)
	response, err := client.Do(request)
	if err != nil {
		return 0, nil, err
	}
	defer response.Body.Close()
	raw, err := io.ReadAll(response.Body)
	return response.StatusCode, raw, err
}

func waitForCondition(t *testing.T, timeout time.Duration, description string, condition func() bool) {
	t.Helper()
	deadline := time.Now().Add(timeout)
	for time.Now().Before(deadline) {
		if condition() {
			return
		}
		time.Sleep(150 * time.Millisecond)
	}
	t.Fatalf("timeout waiting for %s", description)
}

func findStatePlugin(state map[string]any, id string) map[string]any {
	plugins, _ := state["plugins"].([]any)
	for _, raw := range plugins {
		plugin, _ := raw.(map[string]any)
		if plugin["id"] == id {
			return plugin
		}
	}
	return nil
}

func TestRealNativeProcessIntegration(t *testing.T) {
	exe := findNativeExecutable()
	if exe == "" {
		t.Skip("native LyricIsland.exe is not built; set DOTISLE_NATIVE_EXE to run the integration test")
	}
	pipe := fmt.Sprintf("LyricIsland.Settings.test.cpp.%d.%d", os.Getpid(), time.Now().UnixNano())
	t.Setenv("LYRICISLAND_TEST_PIPE", pipe)
	t.Setenv("DOTISLE_TEST_STORE", "1")

	data := t.TempDir()
	cmd := exec.Command(exe, "--demo", "--data-dir", data)
	var output bytes.Buffer
	cmd.Stdout, cmd.Stderr = &output, &output
	if err := cmd.Start(); err != nil {
		t.Fatalf("start native island: %v", err)
	}
	stopped := false
	defer func() {
		if !stopped {
			_ = cmd.Process.Kill()
			_, _ = cmd.Process.Wait()
		}
	}()

	var initial map[string]any
	deadline := time.Now().Add(20 * time.Second)
	for time.Now().Before(deadline) {
		ctx, cancel := context.WithTimeout(context.Background(), 600*time.Millisecond)
		reply, err := island.RequestContext(ctx, "state", nil)
		cancel()
		if err == nil {
			initial = reply
			break
		}
		time.Sleep(150 * time.Millisecond)
	}
	if initial == nil {
		t.Fatalf("native island did not answer state: %s", output.String())
	}
	if pid, _ := initial["processId"].(float64); uint32(pid) != uint32(cmd.Process.Pid) {
		t.Fatalf("native process id mismatch: %v vs %d", initial["processId"], cmd.Process.Pid)
	}
	waitForCondition(t, 10*time.Second, "native island visibility", func() bool {
		ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
		defer cancel()
		reply, err := island.RequestContext(ctx, "state", nil)
		return err == nil && reply["islandVisible"] == true
	})

	apiServer, _, err := StartContext(context.Background(), data, island.RequestContext)
	if err != nil {
		t.Fatalf("start API against native island: %v", err)
	}
	shutdownDone := false
	defer func() {
		if !shutdownDone {
			ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
			_ = Shutdown(ctx, apiServer)
			cancel()
		}
	}()
	rawEndpoint, err := os.ReadFile(DiscoveryPath(data))
	if err != nil {
		t.Fatal(err)
	}
	var endpoint endpointInfo
	if err := json.Unmarshal(rawEndpoint, &endpoint); err != nil || endpoint.Token == "" || endpoint.BaseURL == "" {
		t.Fatalf("discovery = %s %v", rawEndpoint, err)
	}
	client := &http.Client{Timeout: 8 * time.Second}

	status, raw, err := apiJSONCall(client, endpoint.BaseURL, endpoint.Token, http.MethodGet, "/api/v1/capabilities", nil)
	if err != nil || status != http.StatusOK || !strings.Contains(string(raw), "/api/v1/ws") || !strings.Contains(string(raw), "collapse") {
		t.Fatalf("capabilities = %d %s %v", status, raw, err)
	}

	// Publish one item, then enough items to reach the eight-block boundary.
	items := []map[string]any{
		{"id": "build", "title": "Build OK", "detail": "42%"},
		{"id": "item2", "title": "Second", "detail": "two"},
		{"id": "item3", "title": "Third", "detail": "three"},
		{"id": "item4", "title": "Fourth", "detail": "four"},
	}
	for _, item := range items {
		status, raw, err := apiJSONCall(client, endpoint.BaseURL, endpoint.Token, http.MethodPost, "/api/v1/display", item)
		if err != nil || status != http.StatusOK {
			t.Fatalf("display POST %v = %d %s %v", item["id"], status, raw, err)
		}
	}
	fetchState := func() map[string]any {
		status, raw, err := apiJSONCall(client, endpoint.BaseURL, endpoint.Token, http.MethodGet, "/api/v1/state", nil)
		if err != nil || status != http.StatusOK {
			t.Fatalf("state GET = %d %s %v", status, raw, err)
		}
		var state map[string]any
		if err := json.Unmarshal(raw, &state); err != nil {
			t.Fatalf("state JSON: %v %s", err, raw)
		}
		return state
	}
	waitForCondition(t, 10*time.Second, "native API display plugin with eight resolved blocks", func() bool {
		plugin := findStatePlugin(fetchState(), pluginID)
		if plugin == nil || plugin["enabled"] != true || plugin["error"] != "" {
			return false
		}
		views, _ := plugin["views"].(map[string]any)
		blocks, _ := views["island"].([]any)
		if len(blocks) != 8 {
			return false
		}
		first, _ := blocks[0].(map[string]any)
		second, _ := blocks[1].(map[string]any)
		return first["text"] == "Build OK" && second["text"] == "42%"
	})
	state := fetchState()
	components, _ := state["components"].([]any)
	foundComponent := false
	for _, component := range components {
		if component == "plugin:"+pluginID {
			foundComponent = true
		}
	}
	if !foundComponent {
		t.Fatalf("plugin component missing from native island modules: %#v", components)
	}

	status, raw, err = apiJSONCall(client, endpoint.BaseURL, endpoint.Token, http.MethodPost, "/api/v1/commands/islandSelect", "plugin:"+pluginID)
	if err != nil || status != http.StatusOK || !strings.Contains(string(raw), `"success":true`) {
		t.Fatalf("islandSelect plugin = %d %s %v", status, raw, err)
	}
	waitForCondition(t, 5*time.Second, "plugin activity selected on the native island", func() bool {
		return fetchState()["activeComponent"] == "plugin:"+pluginID
	})

	status, raw, err = apiJSONCall(client, endpoint.BaseURL, endpoint.Token, http.MethodPost, "/api/v1/commands/todoSave", map[string]any{
		"title": "API native todo", "content": "from integration test",
	})
	if err != nil || status != http.StatusOK || !strings.Contains(string(raw), `"success":true`) {
		t.Fatalf("todoSave = %d %s %v", status, raw, err)
	}
	waitForCondition(t, 5*time.Second, "native todo saved through HTTP command", func() bool {
		todos, _ := fetchState()["todos"].([]any)
		for _, rawTodo := range todos {
			todo, _ := rawTodo.(map[string]any)
			if todo["title"] == "API native todo" {
				return true
			}
		}
		return false
	})

	wsURL := strings.Replace(endpoint.BaseURL, "http://", "ws://", 1)
	conn, reader := dialWebSocket(t, wsURL, endpoint.Token, "")
	defer conn.Close()
	hello := waitWSEvent(t, conn, reader, func(message map[string]any) bool { return message["type"] == "hello" })
	if hello["apiVersion"] != float64(1) {
		t.Fatalf("native websocket hello = %#v", hello)
	}
	status, raw, err = apiJSONCall(client, endpoint.BaseURL, endpoint.Token, http.MethodPost, "/api/v1/display", map[string]any{
		"id": "build", "title": "Build 2", "detail": "43%",
	})
	if err != nil || status != http.StatusOK {
		t.Fatalf("display update = %d %s %v", status, raw, err)
	}
	displayEvent := waitWSEvent(t, conn, reader, func(message map[string]any) bool {
		return message["type"] == "event" && message["event"] == "display"
	})
	eventData, _ := displayEvent["data"].(map[string]any)
	eventItem, _ := eventData["item"].(map[string]any)
	if eventData["action"] != "upsert" || eventItem["title"] != "Build 2" {
		t.Fatalf("native websocket display event = %#v", displayEvent)
	}
	conn.Close()
	waitForCondition(t, 10*time.Second, "native plugin state refresh after display update", func() bool {
		plugin := findStatePlugin(fetchState(), pluginID)
		if plugin == nil {
			return false
		}
		views, _ := plugin["views"].(map[string]any)
		blocks, _ := views["island"].([]any)
		if len(blocks) == 0 {
			return false
		}
		first, _ := blocks[0].(map[string]any)
		return first["text"] == "Build 2"
	})

	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	err = Shutdown(ctx, apiServer)
	cancel()
	shutdownDone = true
	if err != nil {
		t.Fatalf("API shutdown: %v", err)
	}
	if _, err := os.Stat(DiscoveryPath(data)); !os.IsNotExist(err) {
		t.Fatalf("discovery file still present after shutdown: %v", err)
	}

	exitCtx, exitCancel := context.WithTimeout(context.Background(), 3*time.Second)
	_, _ = island.RequestContext(exitCtx, "exit", nil)
	exitCancel()
	waitDone := make(chan error, 1)
	go func() { waitDone <- cmd.Wait() }()
	select {
	case err := <-waitDone:
		stopped = true
		if err != nil {
			t.Logf("native process exited with %v", err)
		}
	case <-time.After(5 * time.Second):
		_ = cmd.Process.Kill()
		<-waitDone
		stopped = true
		t.Log("native process did not exit after exit command; killed")
	}
}
