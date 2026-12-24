package prefs

import (
	"bytes"
	"os"
	"path/filepath"
	"testing"
)

func TestPreferencesSchemaMigrationStateB(t *testing.T) {
	cases := []struct {
		name string
		raw  string
	}{
		{
			name: "schema_1_with_bom",
			raw:  "\xEF\xBB\xBF" + `{"schema":1,"dark":true,"monet":false,"seed":16711680,"controlCenterTheme":"Swiss","offsetMs":250,"backgrounds":[{"path":"bg1.png","enabled":true,"opacity":0.8}]}`,
		},
		{
			name: "schema_2",
			raw:  `{"schema":2,"dark":true,"monet":false,"seed":16711680,"controlCenterTheme":"Swiss","offsetMs":250,"backgrounds":[{"path":"bg1.png","enabled":true,"opacity":0.8}]}`,
		},
		{
			name: "schema_0_valid_fields",
			raw:  `{"dark":true,"monet":false,"seed":16711680,"controlCenterTheme":"Swiss","offsetMs":250,"backgrounds":[{"path":"bg1.png","enabled":true,"opacity":0.8}]}`,
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			path := filepath.Join(t.TempDir(), "preferences.json")
			if err := os.WriteFile(path, []byte(tc.raw), 0o600); err != nil {
				t.Fatal(err)
			}
			got, _, err := LoadWithRecovery(path)
			if err != nil {
				t.Fatalf("expected lossless migration, got error: %v", err)
			}
			if got.Schema != 3 {
				t.Fatalf("expected schema 3 after migration, got %d", got.Schema)
			}
			if !got.Dark || got.Monet {
				t.Fatalf("lost user theme flags: dark=%v monet=%v", got.Dark, got.Monet)
			}
			if got.ControlCenterTheme != "Gallery" {
				t.Fatalf("expected legacy theme Swiss->Gallery, got %q", got.ControlCenterTheme)
			}
			if got.OffsetMs != 250 || got.Seed != 16711680 {
				t.Fatalf("lost numeric fields: offset=%d seed=%d", got.OffsetMs, got.Seed)
			}
			if len(got.Backgrounds) != 6 || got.Backgrounds[0].Path != "bg1.png" || !got.Backgrounds[0].Enabled || got.Backgrounds[0].Opacity != 0.8 || got.Backgrounds[0].Brightness != 1 {
				t.Fatalf("backgrounds not migrated/normalized properly: %+v", got.Backgrounds)
			}
			if IsCorrupt(path) {
				t.Fatalf("migrated file must not be marked corrupt")
			}
			// Subsequent save must succeed.
			if err := Save(path, &got); err != nil {
				t.Fatalf("save after migration failed: %v", err)
			}
		})
	}
}

func TestPreferencesStateCReadOnlyGuard(t *testing.T) {
	cases := []struct {
		name string
		raw  []byte
	}{
		{"corrupted_json", []byte(`{"schema":3,"dark":true`)},
		{"null_root", []byte(`null`)},
		{"bom_null_root", append([]byte{0xEF, 0xBB, 0xBF}, []byte(`null`)...)},
		{"array_root", []byte(`[1,2,3]`)},
		{"schema_0_unknown_only", []byte(`{"unknownOnly":123}`)},
		{"future_schema_99", []byte(`{"schema":99,"dark":true}`)},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			path := filepath.Join(t.TempDir(), "preferences.json")
			if err := os.WriteFile(path, tc.raw, 0o600); err != nil {
				t.Fatal(err)
			}
			_, _, err := LoadWithRecovery(path)
			if err == nil {
				t.Fatalf("expected error for %s", tc.name)
			}
			if !IsCorrupt(path) {
				t.Fatalf("expected read-only corrupt guard for %s", tc.name)
			}
			next := Default()
			next.Dark = true
			if saveErr := Save(path, &next); saveErr == nil {
				t.Fatalf("Save must be blocked for %s", tc.name)
			}
			after, readErr := os.ReadFile(path)
			if readErr != nil {
				t.Fatal(readErr)
			}
			if !bytes.Equal(after, tc.raw) {
				t.Fatalf("original file was modified: got %q want %q", after, tc.raw)
			}
		})
	}
}

func TestAllFiveStoresBOMNullAndCorruptGuard(t *testing.T) {
	bom := []byte{0xEF, 0xBB, 0xBF}

	t.Run("overview", func(t *testing.T) {
		p := filepath.Join(t.TempDir(), "center-overview.json")
		if err := os.WriteFile(p, append(append([]byte{}, bom...), []byte(`{"view":"scroll","scrollPlugin":true,"cards":["music","todos"]}`)...), 0o600); err != nil {
			t.Fatal(err)
		}
		ov, err := LoadOverview(p)
		if err != nil || ov.View != "scroll" {
			t.Fatalf("BOM overview load failed: ov=%+v err=%v", ov, err)
		}

		// null root -> corrupt + read-only
		nullRaw := []byte("null\n")
		if err := os.WriteFile(p, nullRaw, 0o600); err != nil {
			t.Fatal(err)
		}
		if _, err := LoadOverview(p); err == nil {
			t.Fatal("expected error for null overview root")
		}
		if err := SaveOverview(p, DefaultOverview()); err == nil {
			t.Fatal("expected SaveOverview to be blocked after null root")
		}
		got, _ := os.ReadFile(p)
		if !bytes.Equal(got, nullRaw) {
			t.Fatalf("null overview file overwritten: %q", got)
		}
	})

	t.Run("layout", func(t *testing.T) {
		p := filepath.Join(t.TempDir(), "center-layout.json")
		if err := os.WriteFile(p, append(append([]byte{}, bom...), []byte(`{"sidebar":"collapsed","overviewView":"scroll"}`)...), 0o600); err != nil {
			t.Fatal(err)
		}
		ly, err := LoadCenterLayout(p)
		if err != nil || ly.Sidebar != "collapsed" || ly.OverviewView != "scroll" {
			t.Fatalf("BOM layout load failed: ly=%+v err=%v", ly, err)
		}

		broken := []byte(`{"sidebar":`)
		if err := os.WriteFile(p, broken, 0o600); err != nil {
			t.Fatal(err)
		}
		if _, err := LoadCenterLayout(p); err == nil {
			t.Fatal("expected error for corrupt layout")
		}
		if err := SaveCenterLayout(p, CenterLayout{Sidebar: "expanded"}); err == nil {
			t.Fatal("expected SaveCenterLayout blocked")
		}
		got, _ := os.ReadFile(p)
		if !bytes.Equal(got, broken) {
			t.Fatalf("corrupt layout overwritten: %q", got)
		}
	})

	t.Run("island_editor", func(t *testing.T) {
		p := filepath.Join(t.TempDir(), "island-editor.json")
		if err := os.WriteFile(p, append(append([]byte{}, bom...), []byte(`{"topGap":18,"expandedCornerRadius":32,"dualSatellite":false}`)...), 0o600); err != nil {
			t.Fatal(err)
		}
		ed, err := LoadIslandEditor(p)
		if err != nil || ed.TopGap != 18 || ed.ExpandedCornerRadius != 32 || ed.DualSatellite {
			t.Fatalf("BOM island_editor load failed: ed=%+v err=%v", ed, err)
		}

		nullRaw := []byte("null")
		if err := os.WriteFile(p, nullRaw, 0o600); err != nil {
			t.Fatal(err)
		}
		if _, err := LoadIslandEditor(p); err == nil {
			t.Fatal("expected error for null island_editor")
		}
		if err := SaveIslandEditor(p, DefaultIslandEditor()); err == nil {
			t.Fatal("expected SaveIslandEditor blocked")
		}
		got, _ := os.ReadFile(p)
		if !bytes.Equal(got, nullRaw) {
			t.Fatalf("null island_editor overwritten: %q", got)
		}
	})

	t.Run("quota_editor", func(t *testing.T) {
		p := filepath.Join(t.TempDir(), "quota-editor.json")
		if err := os.WriteFile(p, append(append([]byte{}, bom...), []byte(`{"lowQuotaPinned":false,"refreshEveryFiveMinutes":false,"keepTray":true}`)...), 0o600); err != nil {
			t.Fatal(err)
		}
		qe, err := LoadQuotaEditor(p)
		if err != nil || qe.LowQuotaPinned || qe.RefreshEveryFiveMinute || !qe.KeepTray {
			t.Fatalf("BOM quota_editor load failed: qe=%+v err=%v", qe, err)
		}

		broken := []byte(`{"lowQuotaPinned":`)
		if err := os.WriteFile(p, broken, 0o600); err != nil {
			t.Fatal(err)
		}
		if _, err := LoadQuotaEditor(p); err == nil {
			t.Fatal("expected error for corrupt quota_editor")
		}
		if err := SaveQuotaEditor(p, DefaultQuotaEditor()); err == nil {
			t.Fatal("expected SaveQuotaEditor blocked")
		}
		got, _ := os.ReadFile(p)
		if !bytes.Equal(got, broken) {
			t.Fatalf("corrupt quota_editor overwritten: %q", got)
		}
	})
}

func TestAiConfigAndImAggregatorBOM(t *testing.T) {
	bom := []byte{0xEF, 0xBB, 0xBF}
	dir := t.TempDir()
	settingsPath := filepath.Join(dir, "settings.json")
	payload := append(append([]byte{}, bom...), []byte(`{"AiQuotaMonitor":{"enabled":true,"relayCurrency":"CNY"},"AiSessionMonitor":{"enabled":true,"activeWindowSec":120},"ImAggregator":{"enabled":true,"wechat":true}}`)...)
	if err := os.WriteFile(settingsPath, payload, 0o600); err != nil {
		t.Fatal(err)
	}
	aiCfg, err := LoadAiSettingsCompat(settingsPath)
	if err != nil || !aiCfg.AiQuota.Enabled || aiCfg.AiQuota.RelayCurrency != "CNY" || !aiCfg.AiSession.Enabled || aiCfg.AiSession.ActiveWindowSec != 120 {
		t.Fatalf("BOM ai_config load failed: %+v err=%v", aiCfg, err)
	}
	imCfg, err := LoadImAggregatorFromSettings(settingsPath)
	if err != nil || !imCfg.Enabled || !imCfg.WeChat {
		t.Fatalf("BOM im_aggregator load failed: %+v err=%v", imCfg, err)
	}
}
