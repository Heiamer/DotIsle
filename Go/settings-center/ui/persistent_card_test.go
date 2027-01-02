package ui

import (
	"testing"
)

func persistentWidgetMode(snap map[string]any, id string) string {
	widgets, _ := snap["widgets"].([]any)
	for _, raw := range widgets {
		item, ok := raw.(map[string]any)
		if !ok || item["id"] != id {
			continue
		}
		mode, _ := item["interact_mode"].(string)
		return mode
	}
	return ""
}

func persistentWidgetEnabled(snap map[string]any, id string) (bool, bool) {
	widgets, _ := snap["widgets"].([]any)
	for _, raw := range widgets {
		item, ok := raw.(map[string]any)
		if !ok || item["id"] != id {
			continue
		}
		enabled, _ := item["enabled"].(bool)
		return enabled, true
	}
	return false, false
}

func TestPersistentConfigNormalizesLegacyModes(t *testing.T) {
	app := newTestApp(t)
	stored := map[string]any{
		"mode":         "always_on",
		"layout_style": "inline_strip",
		"widgets": []any{
			map[string]any{"id": "clock", "enabled": true, "interact_mode": "page_only"},
			map[string]any{"id": "weather", "enabled": true, "interact_mode": "expandable"},
			map[string]any{"id": "todo", "enabled": true, "interact_mode": "page_only"},
			map[string]any{"id": "ai_quota", "enabled": true, "interact_mode": "display_only"},
			map[string]any{"id": "cpu", "enabled": true, "interact_mode": "display_only"},
		},
	}
	app.State["persistent"] = stored
	snap := app.persistentConfigSnapshot()
	wantStrip := map[string]string{
		"clock": "display_only", "weather": "display_only", "todo": "expandable",
		"ai_quota": "expandable", "cpu": "display_only",
	}
	for id, want := range wantStrip {
		if got := persistentWidgetMode(snap, id); got != want {
			t.Fatalf("inline_strip %s mode = %q, want %q", id, got, want)
		}
	}

	stored["layout_style"] = "compact_pager"
	snap = app.persistentConfigSnapshot()
	wantPager := map[string]string{
		"clock": "page_only", "weather": "page_only", "todo": "expandable",
		"ai_quota": "expandable", "cpu": "page_only",
	}
	for id, want := range wantPager {
		if got := persistentWidgetMode(snap, id); got != want {
			t.Fatalf("compact_pager %s mode = %q, want %q", id, got, want)
		}
	}
	stored["mode"] = "edge_peek"
	if snap := app.persistentConfigSnapshot(); snap["mode"] != "edge_peek" {
		t.Fatalf("edge_peek mode = %v, want edge_peek", snap["mode"])
	}
	stored["mode"] = "unknown_legacy"
	if snap := app.persistentConfigSnapshot(); snap["mode"] != "always_on" {
		t.Fatalf("unknown mode normalized to %v, want always_on", snap["mode"])
	}
	if stored["mode"] != "unknown_legacy" {
		t.Fatalf("stored mode mutated to %v", stored["mode"])
	}
	if got := persistentWidgetMode(stored, "clock"); got != "page_only" {
		t.Fatalf("stored clock mode mutated to %q", got)
	}
	if got := persistentWidgetMode(stored, "todo"); got != "page_only" {
		t.Fatalf("stored todo mode mutated to %q", got)
	}
}
