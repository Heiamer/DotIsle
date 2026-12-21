package main

import (
	"encoding/json"
	"fmt"
	"reflect"
	"sync"
	"testing"
)

func TestCloneSnapshotDeepIsolatesWeatherCityAndLocalFolders(t *testing.T) {
	if got := cloneSnapshot(nil); got != nil {
		t.Fatalf("cloneSnapshot(nil) = %#v, want nil", got)
	}

	src := map[string]any{
		"isPlaying": true,
		"settings": map[string]any{
			"WeatherCity":  "杭州",
			"LocalFolders": []any{`C:\Lyrics\One`, `C:\Lyrics\Two`},
			"FolderStrings": []string{
				`D:\Lyrics\Three`,
			},
		},
	}

	dst := cloneSnapshot(src)
	dstSettings := dst["settings"].(map[string]any)
	dstSettings["WeatherCity"] = "深圳"
	dstAny := dstSettings["LocalFolders"].([]any)
	dstAny[0] = `E:\Mutated`
	dstSettings["LocalFolders"] = append(dstAny, `E:\Extra`)
	dstStr := dstSettings["FolderStrings"].([]string)
	dstStr[0] = `E:\MutatedString`

	srcSettings := src["settings"].(map[string]any)
	if got := srcSettings["WeatherCity"]; got != "杭州" {
		t.Fatalf("source WeatherCity polluted: got %v, want 杭州", got)
	}
	srcAny := srcSettings["LocalFolders"].([]any)
	if len(srcAny) != 2 || srcAny[0] != `C:\Lyrics\One` {
		t.Fatalf("source LocalFolders polluted: %#v", srcAny)
	}
	srcStr := srcSettings["FolderStrings"].([]string)
	if len(srcStr) != 1 || srcStr[0] != `D:\Lyrics\Three` {
		t.Fatalf("source FolderStrings polluted: %#v", srcStr)
	}
}

func TestCloneSnapshotConcurrentDeepEqualMarshalAndMutation(t *testing.T) {
	origin := map[string]any{
		"isPlaying": true,
		"settings": map[string]any{
			"WeatherCity":  "北京",
			"LocalFolders": []any{`C:\Lyrics\Base`},
		},
	}
	expected := cloneSnapshot(origin)

	const iterations = 300
	var wg sync.WaitGroup
	errCh := make(chan error, 4)

	// Simulates island.worker calling reflect.DeepEqual on previous snapshot.
	wg.Add(1)
	go func() {
		defer wg.Done()
		for i := 0; i < iterations; i++ {
			if !reflect.DeepEqual(origin, expected) {
				errCh <- fmt.Errorf("origin mutated during concurrent deep-clone dispatch at iter %d", i)
				return
			}
		}
	}()

	// Simulates localapi WebSocket goroutine marshaling published snapshot.
	wg.Add(1)
	go func() {
		defer wg.Done()
		for i := 0; i < iterations; i++ {
			published := cloneSnapshot(origin)
			if _, err := json.Marshal(published); err != nil {
				errCh <- fmt.Errorf("json.Marshal failed: %w", err)
				return
			}
		}
	}()

	// Simulates UI thread mutating its cloned snapshot copy.
	wg.Add(1)
	go func() {
		defer wg.Done()
		for i := 0; i < iterations; i++ {
			uiSnap := cloneSnapshot(origin)
			settings := uiSnap["settings"].(map[string]any)
			settings["WeatherCity"] = fmt.Sprintf("上海-%d", i)
			settings["LocalFolders"] = []string{fmt.Sprintf(`C:\Lyrics\%d`, i)}
		}
	}()

	wg.Wait()
	close(errCh)
	for err := range errCh {
		t.Fatal(err)
	}
}
