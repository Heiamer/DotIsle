package ui

import (
	"testing"

	"dotisle/settings/prefs"
)

func TestParsePluginCardsSnapshotZeroFakeCards(t *testing.T) {
	// Empty state must produce 0 cards (never fabricated placeholders).
	empty := parsePluginCardsSnapshot(map[string]any{}, map[string]any{})
	if !empty.enabled || len(empty.cards) != 0 || len(empty.diagnostics) != 0 {
		t.Fatalf("unexpected empty pluginCards snapshot: %+v", empty)
	}

	// Real snapshot with 1 valid card and 1 isolated diagnostic.
	state := map[string]any{
		"pluginCards": map[string]any{
			"enabled":         true,
			"directory":       `C:\DotIsle\Data\PluginCards`,
			"validPlugins":    float64(1),
			"rejectedPlugins": float64(1),
			"cards": []any{
				map[string]any{
					"pluginId":   "build-status",
					"pluginName": "Build Status",
					"title":      "CI Build",
					"value":      "PASS",
					"detail":     "main @ 1c4681c",
				},
			},
			"diagnostics": []any{
				map[string]any{
					"pluginId": "evil-path",
					"code":     "UNSAFE_DATA_FILE",
					"message":  "Plugin manifest dataFile must be a safe relative .json filename",
				},
			},
		},
	}
	snap := parsePluginCardsSnapshot(state, map[string]any{})
	if snap.validCount != 1 || snap.rejectCount != 1 || len(snap.cards) != 1 || len(snap.diagnostics) != 1 {
		t.Fatalf("unexpected parsed snapshot: %+v", snap)
	}
	if snap.cards[0].pluginID != "build-status" || snap.diagnostics[0].code != "UNSAFE_DATA_FILE" {
		t.Fatalf("unexpected card/diag content: %+v / %+v", snap.cards[0], snap.diagnostics[0])
	}

	payload := pluginCardsPayload(prefs.PluginCardsSettings{
		Enabled:           true,
		Directory:         `C:\DotIsle\..\Escape`,
		MaxCards:          100,
		RefreshIntervalMs: 100,
	})
	if payload["directory"] != "" || payload["maxCards"] != prefs.MaxPluginCardsLimit || payload["refreshIntervalMs"] != 500 {
		t.Fatalf("pluginCardsPayload failed sanitization: %+v", payload)
	}
}
