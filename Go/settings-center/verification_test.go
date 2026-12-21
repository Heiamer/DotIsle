package main

import (
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"testing"

	"dotisle/settings/themes"
)

func TestVerifyCenterPassesJSONObjectToDesktopLayout(t *testing.T) {
	origLayout := layoutHealthCheck
	origTheme := themeHealthCheck
	t.Cleanup(func() {
		layoutHealthCheck = origLayout
		themeHealthCheck = origTheme
	})

	var capturedRaw []byte
	layoutHealthCheck = func(value any) (map[string]any, error) {
		if value == nil {
			t.Fatalf("desktop.Layout received nil; expected non-nil JSON object")
		}
		raw, err := json.Marshal(value)
		if err != nil {
			t.Fatalf("json.Marshal(value) failed: %v", err)
		}
		capturedRaw = raw
		return map[string]any{}, nil
	}
	themeHealthCheck = func(seed uint32, dark bool) (themes.Scheme, error) {
		return themes.Scheme{}, nil
	}

	outDir := t.TempDir()
	if err := verifyCenter(outDir, false); err != nil {
		t.Fatalf("verifyCenter returned unexpected error: %v", err)
	}
	if string(capturedRaw) != "{}" {
		t.Fatalf("expected desktop.Layout payload to marshal as {}, got %s", string(capturedRaw))
	}

	rawReport, err := os.ReadFile(filepath.Join(outDir, "report.json"))
	if err != nil {
		t.Fatalf("read report.json: %v", err)
	}
	var report map[string]any
	if err := json.Unmarshal(rawReport, &report); err != nil {
		t.Fatalf("unmarshal report.json: %v", err)
	}
	if ok, _ := report["success"].(bool); !ok {
		t.Fatalf("expected report.json success=true, got %v", report)
	}
}

func TestVerifyCenterPropagatesLayoutError(t *testing.T) {
	origLayout := layoutHealthCheck
	origTheme := themeHealthCheck
	t.Cleanup(func() {
		layoutHealthCheck = origLayout
		themeHealthCheck = origTheme
	})

	layoutHealthCheck = func(value any) (map[string]any, error) {
		return nil, errors.New("layout failed")
	}
	themeHealthCheck = func(seed uint32, dark bool) (themes.Scheme, error) {
		t.Fatalf("themeHealthCheck should not be called after layout failure")
		return themes.Scheme{}, nil
	}

	outDir := t.TempDir()
	err := verifyCenter(outDir, false)
	if err == nil {
		t.Fatalf("expected verifyCenter to return layout error")
	}

	rawReport, readErr := os.ReadFile(filepath.Join(outDir, "report.json"))
	if readErr != nil {
		t.Fatalf("read report.json: %v", readErr)
	}
	var report map[string]any
	if err := json.Unmarshal(rawReport, &report); err != nil {
		t.Fatalf("unmarshal report.json: %v", err)
	}
	if ok, _ := report["success"].(bool); ok {
		t.Fatalf("expected report.json success=false, got %v", report)
	}
	if report["error"] != "layout failed" {
		t.Fatalf("expected error='layout failed', got %v", report["error"])
	}
}
