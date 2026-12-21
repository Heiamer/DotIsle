package prefs

import (
	"os"
	"path/filepath"
	"testing"
)

func TestSaveCreatesDataDirectory(t *testing.T) {
	path := filepath.Join(t.TempDir(), "fresh", "Data", "preferences.json")
	p := Default()
	p.Dark = true
	if err := Save(path, &p); err != nil {
		t.Fatal(err)
	}
	got, err := Load(path)
	if err != nil || !got.Dark {
		t.Fatalf("saved preferences not restored: %v", err)
	}
}

func TestPartialBackgroundKeepsRustDefaults(t *testing.T) {
	path := filepath.Join(t.TempDir(), "preferences.json")
	if err := os.WriteFile(path, []byte(`{"schema":3,"backgrounds":[{"path":"image.png","enabled":true}]}`), 0600); err != nil {
		t.Fatal(err)
	}
	p, err := Load(path)
	if err != nil {
		t.Fatal(err)
	}
	if p.Backgrounds[0].Brightness != 1 || p.Backgrounds[0].Opacity != 0.3 {
		t.Fatalf("partial background lost defaults: %+v", p.Backgrounds[0])
	}
}

func TestUnreadablePreferencesReportsError(t *testing.T) {
	if _, err := Load(t.TempDir()); err == nil {
		t.Fatal("read failure must not be treated as a missing file")
	}
}

func TestLanguageDefaultsToAutoAndRoundTrips(t *testing.T) {
	path := filepath.Join(t.TempDir(), "preferences.json")
	if err := os.WriteFile(path, []byte(`{"schema":3,"dark":true}`), 0600); err != nil {
		t.Fatal(err)
	}
	p, err := Load(path)
	if err != nil {
		t.Fatal(err)
	}
	if p.Language != "auto" {
		t.Fatalf("legacy preferences without language got %q, want auto", p.Language)
	}
	p.Language = "en-US"
	if err := Save(path, &p); err != nil {
		t.Fatal(err)
	}
	got, err := Load(path)
	if err != nil {
		t.Fatal(err)
	}
	if got.Language != "en-US" {
		t.Fatalf("round-tripped language = %q, want en-US", got.Language)
	}
}

func TestLoadWithUTF8BOM(t *testing.T) {
	path := filepath.Join(t.TempDir(), "preferences.json")
	payload := append([]byte{0xEF, 0xBB, 0xBF}, []byte(`{"schema":3,"dark":true,"language":"en-US"}`)...)
	if err := os.WriteFile(path, payload, 0600); err != nil {
		t.Fatal(err)
	}
	got, err := Load(path)
	if err != nil {
		t.Fatalf("Load with UTF-8 BOM failed: %v", err)
	}
	if !got.Dark || got.Language != "en-US" {
		t.Fatalf("Load with UTF-8 BOM got %+v, want Dark=true Language=en-US", got)
	}
}
