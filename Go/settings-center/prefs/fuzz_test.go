package prefs

import (
	"encoding/json"
	"testing"
)

func FuzzParseJSONStrictAndBackupValidation(f *testing.F) {
	f.Add([]byte(`{"SettingsTheme":"Dark","CompactWidth":320,"HiddenDisplay":"Invalid"}`))
	f.Add([]byte("\xef\xbb\xbf{\"schemaVersion\":1,\"appVersion\":\"5.6.4\",\"checksum\":\"0000\",\"settings\":{}}"))
	f.Add([]byte(`{"a":1} trailing`))
	f.Add([]byte(`[[[[[[[[[[[[[[[[[[[[[]]]]]]]]]]]]]]]]]]]]]`))
	f.Add([]byte{})

	f.Fuzz(func(t *testing.T, raw []byte) {
		if len(raw) > 64*1024 {
			raw = raw[:64*1024]
		}
		v, err := parseJSONStrict(raw)
		if err == nil {
			if obj, ok := v.(map[string]any); ok {
				norm := NormalizeSettingsMap(obj)
				if norm == nil {
					t.Fatal("NormalizeSettingsMap returned nil")
				}
				hd, _ := norm["HiddenDisplay"].(string)
				if hd != "None" && hd != "Strip" && hd != "Mini" {
					t.Fatalf("HiddenDisplay not normalized: %q", hd)
				}
			}
		}
		_, _, _ = ValidateBackupBytes(raw)
	})
}

func numVal(t *testing.T, v any) float64 {
	t.Helper()
	switch n := v.(type) {
	case float64:
		return n
	case int:
		return float64(n)
	case int64:
		return float64(n)
	case json.Number:
		f, err := n.Float64()
		if err != nil {
			t.Fatalf("invalid json.Number %q: %v", n, err)
		}
		return f
	default:
		t.Fatalf("expected numeric value, got %T (%v)", v, v)
		return 0
	}
}

func TestNormalizeIslandSettingsInvalidDisplayFields(t *testing.T) {
	raw := map[string]any{
		"SettingsTheme":       "Dark",
		"HiddenDisplay":       "InvalidLegacyHidden",
		"TaskbarStyle":        "InvalidLegacyStyle",
		"TaskbarDockAlign":    "InvalidAlign",
		"TaskbarPosition":     float64(150),
		"TaskbarWidth":        float64(100),
		"CapsuleCornerRadius": float64(0),
		"IslandOpacity":       float64(5),
		"TopFraction":         float64(2.5),
		"CenterX":             float64(-0.5),
	}
	norm := NormalizeSettingsMap(raw)
	if norm["HiddenDisplay"] != "Strip" {
		t.Fatalf("expected HiddenDisplay=Strip, got %v", norm["HiddenDisplay"])
	}
	if norm["TaskbarStyle"] != "Transparent" {
		t.Fatalf("expected TaskbarStyle=Transparent, got %v", norm["TaskbarStyle"])
	}
	if norm["TaskbarDockAlign"] != "Auto" {
		t.Fatalf("expected TaskbarDockAlign=Auto, got %v", norm["TaskbarDockAlign"])
	}
	if got := numVal(t, norm["TaskbarPosition"]); got != 100 {
		t.Fatalf("expected TaskbarPosition=100, got %v", got)
	}
	if got := numVal(t, norm["TaskbarWidth"]); got != 220 {
		t.Fatalf("expected TaskbarWidth=220, got %v", got)
	}
	if got := numVal(t, norm["CapsuleCornerRadius"]); got != 21 {
		t.Fatalf("expected CapsuleCornerRadius=21, got %v", got)
	}
	if got := numVal(t, norm["IslandOpacity"]); got != 20 {
		t.Fatalf("expected IslandOpacity=20, got %v", got)
	}
	if got := numVal(t, norm["TopFraction"]); got != 0.95 {
		t.Fatalf("expected TopFraction=0.95, got %v", got)
	}
	if got := numVal(t, norm["CenterX"]); got != 0.05 {
		t.Fatalf("expected CenterX=0.05, got %v", got)
	}
}
