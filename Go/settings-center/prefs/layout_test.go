package prefs

import (
	"path/filepath"
	"testing"
)

func TestCenterLayoutPersistsOnboardingDismissalFlags(t *testing.T) {
	path := filepath.Join(t.TempDir(), "center-layout.json")
	initial, err := LoadCenterLayout(path)
	if err != nil {
		t.Fatal(err)
	}
	if initial.QuickStartDismissed || initial.WeatherCityPromptDismissed {
		t.Fatalf("fresh layout should not pre-dismiss onboarding flags: %+v", initial)
	}

	initial.QuickStartDismissed = true
	initial.WeatherCityPromptDismissed = true
	if err := SaveCenterLayout(path, initial); err != nil {
		t.Fatal(err)
	}

	reloaded, err := LoadCenterLayout(path)
	if err != nil {
		t.Fatal(err)
	}
	if !reloaded.QuickStartDismissed || !reloaded.WeatherCityPromptDismissed {
		t.Fatalf("dismissal flags did not persist: %+v", reloaded)
	}
}
