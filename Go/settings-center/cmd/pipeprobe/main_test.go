//go:build windows

package main

import "testing"

func TestFieldNestedLookup(t *testing.T) {
	state := map[string]any{
		"success": true,
		"settings": map[string]any{
			"OffsetMilliseconds": float64(-300),
			"Motion": map[string]any{
				"Duration": float64(480),
			},
		},
		"scalar": "plain",
	}

	if got := field(state, "settings", "OffsetMilliseconds"); got != float64(-300) {
		t.Fatalf("got %v, want -300", got)
	}
	if got := field(state, "settings", "Motion", "Duration"); got != float64(480) {
		t.Fatalf("got %v, want 480", got)
	}
	if got := field(state, "settings", "missing"); got != nil {
		t.Fatalf("expected nil for missing key, got %v", got)
	}
	if got := field(state, "scalar", "nested"); got != nil {
		t.Fatalf("expected nil when traversing non-map, got %v", got)
	}
	if got := field(state); got != nil {
		t.Fatalf("expected nil for empty path, got %v", got)
	}
	if got := field(nil, "a"); got != nil {
		t.Fatalf("expected nil for nil map, got %v", got)
	}
}
