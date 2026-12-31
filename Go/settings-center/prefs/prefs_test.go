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

func TestPreferencesCloneDeepCopyAndNilSemantics(t *testing.T) {
	orig := Default()
	orig.Dark = true
	orig.Backgrounds[0].Path = `C:\wallpapers\orig.png`
	orig.Backgrounds[0].Enabled = true
	orig.LocalFolders = []string{`C:\Lyrics\A`, `C:\Lyrics\B`}

	cloned := orig.Clone()
	cloned.Backgrounds[0].Path = `C:\wallpapers\deleted.png`
	cloned.Backgrounds[0].Enabled = false
	cloned.LocalFolders[0] = `C:\Lyrics\Mutated`
	cloned.Dark = false

	if orig.Backgrounds[0].Path != `C:\wallpapers\orig.png` || !orig.Backgrounds[0].Enabled {
		t.Fatalf("mutating cloned Backgrounds corrupted original: %+v", orig.Backgrounds[0])
	}
	if orig.LocalFolders[0] != `C:\Lyrics\A` {
		t.Fatalf("mutating cloned LocalFolders corrupted original: %+v", orig.LocalFolders)
	}
	if !orig.Dark {
		t.Fatal("mutating cloned scalar fields corrupted original")
	}

	// Preserve nil vs non-nil empty slices.
	nilPrefs := Preferences{}
	nilClone := nilPrefs.Clone()
	if nilClone.Backgrounds != nil || nilClone.LocalFolders != nil {
		t.Fatalf("nil slices must remain nil after Clone: bg=%#v folders=%#v", nilClone.Backgrounds, nilClone.LocalFolders)
	}

	emptyPrefs := Preferences{
		Backgrounds:  []Background{},
		LocalFolders: []string{},
	}
	emptyClone := emptyPrefs.Clone()
	if emptyClone.Backgrounds == nil || len(emptyClone.Backgrounds) != 0 {
		t.Fatalf("empty Backgrounds slice must stay non-nil empty after Clone: %#v", emptyClone.Backgrounds)
	}
	if emptyClone.LocalFolders == nil || len(emptyClone.LocalFolders) != 0 {
		t.Fatalf("empty LocalFolders slice must stay non-nil empty after Clone: %#v", emptyClone.LocalFolders)
	}
}
