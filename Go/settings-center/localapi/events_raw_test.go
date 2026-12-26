package localapi

import (
	"encoding/json"
	"sync"
	"testing"
)

func TestPublishRawMatchesPublishAndRejectsInvalidJSON(t *testing.T) {
	srv := &Server{
		events: snapshotStream{changed: make(chan struct{})},
	}

	raw := []byte(`{"version":"5.6.4","isPlaying":true,"title":"AsyncCover"}`)
	srv.PublishRaw(raw)

	srv.events.Lock()
	ev1 := srv.events.latest
	srv.events.Unlock()

	if ev1.sequence != 1 {
		t.Fatalf("expected sequence=1, got %d", ev1.sequence)
	}
	var parsed map[string]any
	if err := json.Unmarshal([]byte(ev1.payload), &parsed); err != nil {
		t.Fatalf("published payload is not valid JSON: %v (%s)", err, ev1.payload)
	}
	if parsed["type"] != "snapshot" {
		t.Fatalf("unexpected type: %v", parsed["type"])
	}
	state, _ := parsed["state"].(map[string]any)
	if state["title"] != "AsyncCover" {
		t.Fatalf("unexpected state.title: %v", state["title"])
	}

	// Invalid / empty JSON must be safely ignored without advancing sequence.
	srv.PublishRaw(nil)
	srv.PublishRaw([]byte(`{not-valid-json`))
	srv.events.Lock()
	seqAfterInvalid := srv.events.latest.sequence
	srv.events.Unlock()
	if seqAfterInvalid != 1 {
		t.Fatalf("invalid raw JSON should not advance sequence, got %d", seqAfterInvalid)
	}

	// Concurrent PublishRaw calls must be race-free under -race.
	var wg sync.WaitGroup
	for i := 0; i < 16; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for j := 0; j < 20; j++ {
				srv.PublishRaw(raw)
			}
		}()
	}
	wg.Wait()
	srv.events.Lock()
	finalSeq := srv.events.latest.sequence
	srv.events.Unlock()
	if finalSeq != 1+16*20 {
		t.Fatalf("expected final sequence=%d, got %d", 1+16*20, finalSeq)
	}
}
