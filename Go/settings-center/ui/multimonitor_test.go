package ui

import (
	"testing"

	"dotisle/settings/prefs"
)

func TestSecondaryPhysicalDisplaysZeroGhostMonitors(t *testing.T) {
	single := []physicalDisplayInfo{
		{id: "MON-1", device: `\\.\DISPLAY1`, label: "显示器 1 · 主屏", primary: true, dpi: 96},
	}
	if got := secondaryPhysicalDisplays(single, ""); len(got) != 0 {
		t.Fatalf("single monitor must yield 0 secondary displays, got %d", len(got))
	}

	dual := []physicalDisplayInfo{
		{id: "MON-1", device: `\\.\DISPLAY1`, label: "显示器 1 · 主屏", primary: true, dpi: 96},
		{id: "MON-2", device: `\\.\DISPLAY2`, label: "显示器 2", primary: false, dpi: 144},
	}
	sec := secondaryPhysicalDisplays(dual, "")
	if len(sec) != 1 || sec[0].id != "MON-2" {
		t.Fatalf("expected MON-2 as secondary, got %+v", sec)
	}

	// If user explicitly set MON-2 as primary island display, MON-1 becomes secondary.
	secSwapped := secondaryPhysicalDisplays(dual, "MON-2")
	if len(secSwapped) != 1 || secSwapped[0].id != "MON-1" {
		t.Fatalf("expected MON-1 as secondary when Display=MON-2, got %+v", secSwapped)
	}
}

func TestToggleSecondaryDisplayAndPayload(t *testing.T) {
	cfg := prefs.DefaultMultiMonitorSettings()
	cfg.Enabled = true
	cfg = toggleSecondaryDisplay(cfg, "MON-2")
	if !containsDisplayID(cfg.EnabledDisplays, "MON-2", "") {
		t.Fatalf("MON-2 should be enabled: %+v", cfg.EnabledDisplays)
	}
	cfg = toggleSecondaryDisplay(cfg, "mon-2")
	if containsDisplayID(cfg.EnabledDisplays, "MON-2", "") {
		t.Fatalf("MON-2 should be removed on second toggle: %+v", cfg.EnabledDisplays)
	}

	payload := multiMonitorPayload(cfg)
	if payload["enabled"] != true || payload["routingMode"] != prefs.RoutingMirror || payload["perMonitorFullscreenHide"] != true {
		t.Fatalf("unexpected IPC payload: %+v", payload)
	}
}
