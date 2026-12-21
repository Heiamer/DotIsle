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

func TestVerifyThemeTokensValidatesRealTokens60AndRejectsInvalidPalettes(t *testing.T) {
	if err := verifyThemeTokens(themes.Tokens60); err != nil {
		t.Fatalf("verifyThemeTokens(themes.Tokens60) failed: %v", err)
	}

	cases := []struct {
		name   string
		mutate func(light, dark *themes.Palette60)
	}{
		{
			name:   "light Dark flag wrong",
			mutate: func(light, _ *themes.Palette60) { light.Dark = true },
		},
		{
			name:   "dark Dark flag wrong",
			mutate: func(_, dark *themes.Palette60) { dark.Dark = false },
		},
		{
			name:   "light BgCanvas zero",
			mutate: func(light, _ *themes.Palette60) { light.BgCanvas = 0 },
		},
		{
			name:   "identical light and dark BgCanvas",
			mutate: func(light, dark *themes.Palette60) { dark.BgCanvas = light.BgCanvas },
		},
		{
			name:   "light BgSurface zero",
			mutate: func(light, _ *themes.Palette60) { light.BgSurface = 0 },
		},
		{
			name:   "dark TextPrimary zero",
			mutate: func(_, dark *themes.Palette60) { dark.TextPrimary = 0 },
		},
		{
			name:   "dark Accent zero",
			mutate: func(_, dark *themes.Palette60) { dark.Accent = 0 },
		},
		{
			name:   "light SemFocus zero",
			mutate: func(light, _ *themes.Palette60) { light.SemFocus = 0 },
		},
		{
			name:   "dark SemCritical zero",
			mutate: func(_, dark *themes.Palette60) { dark.SemCritical = 0 },
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			light := themes.Tokens60(false)
			dark := themes.Tokens60(true)
			tc.mutate(&light, &dark)
			err := verifyThemeTokens(func(isDark bool) themes.Palette60 {
				if isDark {
					return dark
				}
				return light
			})
			if err == nil {
				t.Fatalf("expected error for %s, got nil", tc.name)
			}
		})
	}
}

func TestVerifyCenterPropagatesThemeError(t *testing.T) {
	origLayout := layoutHealthCheck
	origTheme := themeHealthCheck
	t.Cleanup(func() {
		layoutHealthCheck = origLayout
		themeHealthCheck = origTheme
	})

	layoutHealthCheck = func(value any) (map[string]any, error) {
		return map[string]any{}, nil
	}
	themeHealthCheck = func() error {
		return errors.New("theme tokens invalid")
	}

	outDir := t.TempDir()
	err := verifyCenter(outDir, false)
	if err == nil {
		t.Fatalf("expected verifyCenter to return theme error")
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
	if report["error"] != "theme tokens invalid" {
		t.Fatalf("expected error='theme tokens invalid', got %v", report["error"])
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
	themeHealthCheck = func() error {
		t.Fatalf("themeHealthCheck should not be called after layout failure")
		return nil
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
