package ui

import (
	"testing"

	"dotisle/settings/prefs"
)

func TestToggleSecondaryDisplayAutoEnablesMasterSwitch(t *testing.T) {
	cfg := prefs.MultiMonitorSettings{
		Enabled:                  false,
		RoutingMode:              "Mirror",
		PerMonitorFullscreenHide: true,
		EnabledDisplays:          nil,
	}

	// 勾选副屏时自动开启总开关
	next := toggleSecondaryDisplay(cfg, "MON-2", `\\.\DISPLAY2`)
	if !next.Enabled {
		t.Fatalf("expected enabling a secondary display to auto-enable master switch")
	}
	if !containsDisplayID(next.EnabledDisplays, "MON-2", `\\.\DISPLAY2`) {
		t.Fatalf("expected MON-2 to be present in EnabledDisplays, got %#v", next.EnabledDisplays)
	}

	// 再次取消勾选时仅移除该副屏，不强行改变总开关
	afterOff := toggleSecondaryDisplay(next, "MON-2", `\\.\DISPLAY2`)
	if len(afterOff.EnabledDisplays) != 0 {
		t.Fatalf("expected MON-2 removed, got %#v", afterOff.EnabledDisplays)
	}
}
