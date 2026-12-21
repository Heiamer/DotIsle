package ui

import (
	"encoding/json"
	"errors"
	"fmt"
	"reflect"
	"sync"
	"testing"
)

func TestApplyCitySaveReplyCopyOnWriteDoesNotMutateSharedSnapshot(t *testing.T) {
	a := newTestApp(t)
	origSettings := map[string]any{
		"WeatherCity":  "北京",
		"LocalFolders": []any{`C:\Lyrics\Init`},
	}
	origState := map[string]any{
		"settings": origSettings,
	}
	a.State = origState
	draft := &cityPromptState{text: "上海", sent: "上海", saving: true}
	a.cityPrompt = draft

	a.applyCitySaveReply(draft, map[string]any{"success": true}, nil)

	if got := a.configuredWeatherCity(); got != "上海" {
		t.Fatalf("updated WeatherCity = %q, want 上海", got)
	}
	if got := origSettings["WeatherCity"]; got != "北京" {
		t.Fatalf("shared settings map mutated in place: WeatherCity = %v", got)
	}
	if origState["settings"].(map[string]any)["WeatherCity"] != "北京" {
		t.Fatalf("shared state map mutated in place: %#v", origState["settings"])
	}
}

func TestApplyLocalLyricFoldersReplyCopyOnWriteAndSliceIsolation(t *testing.T) {
	a := newTestApp(t)
	origSettings := map[string]any{
		"WeatherCity":  "北京",
		"LocalFolders": []any{`C:\Lyrics\Old`},
	}
	origState := map[string]any{
		"settings": origSettings,
	}
	a.State = origState
	a.localFoldersPending = true

	// Failed reply must not mutate state or preferences.
	a.applyLocalLyricFoldersReply([]string{`C:\Lyrics\Failed`}, nil, errors.New("pipe closed"))
	if a.localFoldersPending {
		t.Fatal("localFoldersPending remained true after failure")
	}
	if got := a.localLyricFolders(); len(got) != 1 || got[0] != `C:\Lyrics\Old` {
		t.Fatalf("failed reply mutated LocalFolders: %#v", got)
	}

	// Successful reply must copy-on-write State/settings and isolate the slice.
	input := []string{`C:\Lyrics\NewA`, `C:\Lyrics\NewB`}
	a.localFoldersPending = true
	a.applyLocalLyricFoldersReply(input, map[string]any{"success": true}, nil)
	input[0] = `Z:\CallerMutated`

	got := a.localLyricFolders()
	if len(got) != 2 || got[0] != `C:\Lyrics\NewA` || got[1] != `C:\Lyrics\NewB` {
		t.Fatalf("updated LocalFolders = %#v, want [C:\\Lyrics\\NewA C:\\Lyrics\\NewB]", got)
	}
	if len(a.Prefs.LocalFolders) != 2 || a.Prefs.LocalFolders[0] != `C:\Lyrics\NewA` {
		t.Fatalf("Prefs.LocalFolders polluted by caller mutation: %#v", a.Prefs.LocalFolders)
	}
	if origFolders := origSettings["LocalFolders"].([]any); len(origFolders) != 1 || origFolders[0] != `C:\Lyrics\Old` {
		t.Fatalf("shared settings map mutated in place: %#v", origFolders)
	}
	if origState["settings"].(map[string]any)["LocalFolders"].([]any)[0] != `C:\Lyrics\Old` {
		t.Fatalf("shared state map mutated in place: %#v", origState["settings"])
	}
}

func TestSnapshotMutationsConcurrentWithDeepEqualAndMarshal(t *testing.T) {
	a := newTestApp(t)
	sharedSettings := map[string]any{
		"WeatherCity":  "北京",
		"LocalFolders": []any{`C:\Lyrics\Base`},
	}
	sharedSnapshot := map[string]any{
		"isPlaying": true,
		"settings":  sharedSettings,
	}
	baseline := map[string]any{
		"isPlaying": true,
		"settings": map[string]any{
			"WeatherCity":  "北京",
			"LocalFolders": []any{`C:\Lyrics\Base`},
		},
	}

	const iterations = 200
	var wg sync.WaitGroup
	errCh := make(chan error, 4)

	// Reader 1: simulates island.worker running reflect.DeepEqual on sharedSnapshot.
	wg.Add(1)
	go func() {
		defer wg.Done()
		for i := 0; i < iterations; i++ {
			if !reflect.DeepEqual(sharedSnapshot, baseline) {
				errCh <- fmt.Errorf("sharedSnapshot mutated at iter %d", i)
				return
			}
		}
	}()

	// Reader 2: simulates localapi WebSocket running json.Marshal on sharedSnapshot.
	wg.Add(1)
	go func() {
		defer wg.Done()
		for i := 0; i < iterations; i++ {
			if _, err := json.Marshal(sharedSnapshot); err != nil {
				errCh <- fmt.Errorf("json.Marshal(sharedSnapshot) failed: %w", err)
				return
			}
		}
	}()

	// Writer: simulates UI thread repeatedly receiving sharedSnapshot and running
	// applyCitySaveReply + applyLocalLyricFoldersReply.
	wg.Add(1)
	go func() {
		defer wg.Done()
		for i := 0; i < iterations; i++ {
			a.State = sharedSnapshot
			draft := &cityPromptState{
				text:   fmt.Sprintf("城市-%d", i),
				sent:   fmt.Sprintf("城市-%d", i),
				saving: true,
			}
			a.cityPrompt = draft
			a.applyCitySaveReply(draft, map[string]any{"success": true}, nil)

			a.State = sharedSnapshot
			a.localFoldersPending = true
			a.applyLocalLyricFoldersReply(
				[]string{fmt.Sprintf(`C:\Lyrics\%d`, i)},
				map[string]any{"success": true},
				nil,
			)
		}
	}()

	wg.Wait()
	close(errCh)
	for err := range errCh {
		t.Fatal(err)
	}
}
