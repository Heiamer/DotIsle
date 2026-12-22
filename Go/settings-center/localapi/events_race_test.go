package localapi

import (
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"reflect"
	"strings"
	"sync"
	"testing"

	"golang.org/x/net/websocket"
)

func TestCloneSnapshotIsolatesNestedSettingsAndSlices(t *testing.T) {
	if got := CloneSnapshot(nil); got != nil {
		t.Fatalf("CloneSnapshot(nil) = %#v, want nil", got)
	}

	orig := map[string]any{
		"isPlaying": true,
		"settings": map[string]any{
			"WeatherCity":  "北京",
			"LocalFolders": []any{`C:\Music\A`, `C:\Music\B`},
			"ExtraFolders": []string{`D:\Lyrics\One`},
			"Motion": map[string]any{
				"Duration": float64(480),
				"Spring":   map[string]any{"Mass": float64(0.8)},
			},
		},
		"overviewWidgets": []any{
			map[string]any{
				"kind":   "weather",
				"config": map[string]any{"city": "北京"},
			},
		},
		"emptyMap":   map[string]any{},
		"emptySlice": []any{},
	}

	cloned := CloneSnapshot(orig)

	clonedSettings := cloned["settings"].(map[string]any)
	clonedSettings["WeatherCity"] = "上海"
	clonedFoldersAny := clonedSettings["LocalFolders"].([]any)
	clonedFoldersAny[0] = `Z:\Mutated`
	clonedSettings["LocalFolders"] = append(clonedFoldersAny, `Z:\Added`)
	clonedFoldersStr := clonedSettings["ExtraFolders"].([]string)
	clonedFoldersStr[0] = `Z:\MutatedStr`
	clonedSettings["Motion"].(map[string]any)["Spring"].(map[string]any)["Mass"] = float64(2.5)
	cloned["overviewWidgets"].([]any)[0].(map[string]any)["config"].(map[string]any)["city"] = "广州"

	origSettings := orig["settings"].(map[string]any)
	if got := origSettings["WeatherCity"]; got != "北京" {
		t.Fatalf("source WeatherCity mutated to %v", got)
	}
	origFoldersAny := origSettings["LocalFolders"].([]any)
	if len(origFoldersAny) != 2 || origFoldersAny[0] != `C:\Music\A` {
		t.Fatalf("source LocalFolders mutated to %#v", origFoldersAny)
	}
	origFoldersStr := origSettings["ExtraFolders"].([]string)
	if len(origFoldersStr) != 1 || origFoldersStr[0] != `D:\Lyrics\One` {
		t.Fatalf("source ExtraFolders mutated to %#v", origFoldersStr)
	}
	if got := origSettings["Motion"].(map[string]any)["Spring"].(map[string]any)["Mass"]; got != float64(0.8) {
		t.Fatalf("source nested Motion.Spring.Mass mutated to %v", got)
	}
	if got := orig["overviewWidgets"].([]any)[0].(map[string]any)["config"].(map[string]any)["city"]; got != "北京" {
		t.Fatalf("source overviewWidgets city mutated to %v", got)
	}
	if cloned["emptyMap"] == nil || cloned["emptySlice"] == nil {
		t.Fatal("empty non-nil containers must stay non-nil after CloneSnapshot")
	}
}

func TestPublishAndCloneSnapshotConcurrentDeepEqualAndMarshal(t *testing.T) {
	origin := map[string]any{
		"isPlaying": true,
		"settings": map[string]any{
			"WeatherCity":  "北京",
			"LocalFolders": []any{`C:\Lyrics\Init`},
		},
	}
	baseline := CloneSnapshot(origin)

	srv := &Server{
		sockets: make(chan struct{}, 4),
		done:    make(chan struct{}),
		events:  snapshotStream{changed: make(chan struct{})},
	}
	defer close(srv.done)

	ts := httptest.NewServer(http.HandlerFunc(srv.stream))
	defer ts.Close()

	wsURL := "ws" + strings.TrimPrefix(ts.URL, "http")
	conn, err := websocket.Dial(wsURL, "", ts.URL)
	if err != nil {
		t.Fatalf("websocket.Dial failed: %v", err)
	}
	defer conn.Close()

	const iterations = 200
	var wg sync.WaitGroup
	errCh := make(chan error, 4)

	// Reader 1: simulates island.worker calling reflect.DeepEqual on origin.
	wg.Add(1)
	go func() {
		defer wg.Done()
		for i := 0; i < iterations; i++ {
			if !reflect.DeepEqual(origin, baseline) {
				errCh <- fmt.Errorf("origin diverged from baseline at iter %d", i)
				return
			}
		}
	}()

	// Reader 2: simulates localapi WebSocket consumer marshaling published snapshots.
	wg.Add(1)
	go func() {
		defer wg.Done()
		for i := 0; i < iterations; i++ {
			if _, err := json.Marshal(origin); err != nil {
				errCh <- fmt.Errorf("json.Marshal(origin) failed: %w", err)
				return
			}
		}
	}()

	// Writer: simulates main.go deep-cloning for UI + Publish, plus a direct Publish
	// caller mutating its own map after Publish returns.
	wg.Add(1)
	go func() {
		defer wg.Done()
		for i := 0; i < iterations; i++ {
			uiSnap := CloneSnapshot(origin)
			uiSettings := uiSnap["settings"].(map[string]any)
			uiSettings["WeatherCity"] = fmt.Sprintf("城市-%d", i)
			uiSettings["LocalFolders"] = []string{fmt.Sprintf(`C:\Lyrics\%d`, i)}

			pubSnap := CloneSnapshot(origin)
			srv.Publish(pubSnap)
			// Mutate pubSnap immediately after Publish to verify defensive cloning in Publish.
			pubSettings := pubSnap["settings"].(map[string]any)
			pubSettings["WeatherCity"] = fmt.Sprintf("post-publish-%d", i)
			pubSettings["LocalFolders"] = []string{fmt.Sprintf(`D:\Mutated\%d`, i)}
		}
	}()

	// Receive at least one snapshot frame over the real WebSocket to confirm json.Marshal ran.
	var msg string
	if err := websocket.Message.Receive(conn, &msg); err != nil {
		t.Fatalf("websocket receive failed: %v", err)
	}
	if !strings.Contains(msg, `"type":"snapshot"`) {
		t.Fatalf("unexpected websocket payload: %s", msg)
	}

	wg.Wait()
	close(errCh)
	for err := range errCh {
		t.Fatal(err)
	}
}
