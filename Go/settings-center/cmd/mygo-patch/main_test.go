package main

import (
	"go/format"
	"strings"
	"testing"
)

func TestPrepareRejectsInvalidOutPaths(t *testing.T) {
	cases := []string{
		"",
		"go.mod",
		"/tmp/go.mod",
		"/tmp/center.txt",
		"/tmp/center",
	}
	for _, out := range cases {
		if err := prepare("go", out); err == nil {
			t.Errorf("prepare(%q) unexpectedly succeeded", out)
		}
	}
}

func TestEmbeddedPatchSourcesAreValidFormattedGo(t *testing.T) {
	sources := map[string]string{
		"textPresetAPI": textPresetAPI,
		"fontAPI":       fontAPI,
		"hardwareAPI":   hardwareAPI,
		"hardwareTests": hardwareTests,
	}
	for name, src := range sources {
		if strings.TrimSpace(src) == "" {
			t.Errorf("%s is empty", name)
			continue
		}
		if _, err := format.Source([]byte(src)); err != nil {
			t.Errorf("%s failed go/format: %v", name, err)
		}
	}
}

func TestPatchTableAnchorsNonEmptyAndDistinct(t *testing.T) {
	if len(patches) == 0 {
		t.Fatal("patches table must not be empty")
	}
	for rel, edits := range patches {
		if strings.TrimSpace(rel) == "" || len(edits) == 0 {
			t.Errorf("invalid patch entry for %q", rel)
		}
		for i, ed := range edits {
			if ed.from == "" || ed.to == "" {
				t.Errorf("patch %s[%d] has empty from/to", rel, i)
			}
			if ed.from == ed.to {
				t.Errorf("patch %s[%d] is a no-op", rel, i)
			}
		}
	}
}
