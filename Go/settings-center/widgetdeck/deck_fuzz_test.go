package widgetdeck

import (
	"encoding/json"
	"testing"
)

func FuzzParseAndValidateDeck(f *testing.F) {
	for _, preset := range BuiltinDeckPresets() {
		if raw, err := json.Marshal(preset); err == nil {
			f.Add(raw)
			if len(raw) > 12 {
				f.Add(raw[:len(raw)/2])
			}
		}
	}
	f.Add([]byte{})
	f.Add([]byte("{}"))
	f.Add([]byte(`{"format":"dotisle.deck.v1","schemaVersion":1,"id":"d1","name":"n","widgets":[{"kind":"clock","size":"small"}]}`))

	f.Fuzz(func(t *testing.T, raw []byte) {
		deck, err := ParseAndValidateDeck(raw)
		if err == nil {
			_ = deck.ToWidgetAddPayloads(nil)
		}
	})
}

func FuzzParseWidgetPackageAndAudit(f *testing.F) {
	goodSpec := map[string]any{
		"schemaVersion": 1,
		"id":            "fuzz-water",
		"name":          "模糊测试组件",
		"permissions": map[string]any{
			"allowedHosts":       []any{"api.github.com"},
			"allowSystemMetrics": true,
		},
		"layout": map[string]any{"type": "text", "text": "ok"},
	}
	if pkgBytes, _, err := ExportWidgetPackage(goodSpec); err == nil {
		f.Add(pkgBytes)
		if len(pkgBytes) > 16 {
			f.Add(pkgBytes[:len(pkgBytes)/2])
		}
	}
	f.Add([]byte{})
	f.Add([]byte("{}"))
	f.Add([]byte(`{"format":"dotisle.widget.v1","schemaVersion":1,"checksumSha256":"deadbeef","spec":{"schemaVersion":1,"id":"x","name":"y"}}`))

	f.Fuzz(func(t *testing.T, raw []byte) {
		_, _, _ = ParseWidgetPackage(raw)
		var spec map[string]any
		if json.Unmarshal(raw, &spec) == nil && spec != nil {
			_, _ = AuditWidgetSpec(spec)
		}
	})
}
