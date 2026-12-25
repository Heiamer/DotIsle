package prefs

import (
	"bytes"
	"slices"
	"testing"
)

func TestBackupSortingCanonicalAndStrippedCategories(t *testing.T) {
	// Empty and nil inputs.
	if got := SummarizeStrippedCategories(nil); len(got) != 0 {
		t.Fatalf("SummarizeStrippedCategories(nil) = %+v, want empty", got)
	}
	if got := SummarizeStrippedCategories([]string{}); len(got) != 0 {
		t.Fatalf("SummarizeStrippedCategories(empty) = %+v, want empty", got)
	}

	// Single and duplicate categories sorted ascending by category key.
	cats := SummarizeStrippedCategories([]string{
		"mailAccounts[0].password",
		"aiQuota.providers[0].apiKey",
		"mailAccounts[1].password",
		"calendar.icsToken",
	})
	if len(cats) == 0 {
		t.Fatal("expected non-empty category summaries")
	}
	names := make([]string, len(cats))
	for i, c := range cats {
		names[i] = c.Category
	}
	if !slices.IsSorted(names) {
		t.Fatalf("SummarizeStrippedCategories not sorted: %v", names)
	}

	// StripSensitiveFields deterministic sorted order with nested maps & nil stripped slice.
	payload := map[string]any{
		"z_safe":   "ok",
		"a_secret": "top-secret-value",
		"m_nested": map[string]any{
			"z_token": "tok-1",
			"a_token": "tok-2",
			"keep":    "yes",
		},
	}
	var stripped []string
	cleaned := StripSensitiveFields(payload, "", &stripped)
	if cleanedMap, ok := cleaned.(map[string]any); !ok || cleanedMap["z_safe"] != "ok" {
		t.Fatalf("unexpected cleaned map: %+v", cleaned)
	}
	if !slices.IsSorted(stripped) {
		t.Fatalf("stripped paths not sorted: %v", stripped)
	}
	if len(stripped) != 3 {
		t.Fatalf("stripped = %v, want 3 entries", stripped)
	}

	// Nil stripped pointer must not panic.
	_ = StripSensitiveFields(payload, "", nil)

	// Canonical JSON must emit map keys in strictly sorted order.
	var buf bytes.Buffer
	appendCanonicalJSON(&buf, map[string]any{
		"c": 3,
		"a": map[string]any{"y": 2, "x": 1},
		"b": []any{1, 2},
	})
	want := `{"a":{"x":1,"y":2},"b":[1,2],"c":3}`
	if buf.String() != want {
		t.Fatalf("canonical JSON = %s, want %s", buf.String(), want)
	}
}
