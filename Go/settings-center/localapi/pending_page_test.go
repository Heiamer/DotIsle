package localapi

import "testing"

func TestResolvePendingPageCoversAllKnownValues(t *testing.T) {
	wantTargets := map[string]PendingPageTarget{
		"timers":          PendingTargetFocus,
		"focus":           PendingTargetFocus,
		"todos":           PendingTargetTodos,
		"overview":        PendingTargetOverview,
		"gestureTutorial": PendingTargetGestureTutorial,
		"plugins":         PendingTargetPlugins,
		"extensions":      PendingTargetExtensions,
		"quota":           PendingTargetQuota,
		"mail":            PendingTargetMail,
		"calendar":        PendingTargetCalendar,
		"hydration":       PendingTargetHydration,
		"water":           PendingTargetHydration,
		"sedentary":       PendingTargetSedentary,
		"stand":           PendingTargetSedentary,
		"reminders":       PendingTargetSedentary,
		"widgets":         PendingTargetWidgets,
		"notifications":   PendingTargetNotifications,
		"island":          PendingTargetIsland,
		"layout":          PendingTargetLayout,
		"music":           PendingTargetMusic,
		"lyrics":          PendingTargetMusic,
		"about":           PendingTargetAbout,
		"updates":         PendingTargetAbout,
		"update":          PendingTargetAbout,
		"settings":        PendingTargetSettings,
	}

	if len(KnownPendingPageValues) != len(wantTargets) {
		t.Fatalf("KnownPendingPageValues count = %d, want %d", len(KnownPendingPageValues), len(wantTargets))
	}

	for _, raw := range KnownPendingPageValues {
		want, ok := wantTargets[raw]
		if !ok {
			t.Fatalf("unexpected token in KnownPendingPageValues: %q", raw)
		}
		got := ResolvePendingPage(raw)
		if got.Target != want || got.Fallback {
			t.Errorf("ResolvePendingPage(%q) = %+v, want Target=%q Fallback=false", raw, got, want)
		}
		if got.Normalized != raw {
			t.Errorf("ResolvePendingPage(%q).Normalized = %q, want %q", raw, got.Normalized, raw)
		}
	}
}

func TestResolvePendingPageNormalizationAndFallback(t *testing.T) {
	cases := []struct {
		raw        string
		wantNorm   string
		wantTarget PendingPageTarget
		wantFall   bool
	}{
		{"", "", PendingTargetNone, false},
		{"   \t\r\n  ", "", PendingTargetNone, false},
		{"  Focus  ", "focus", PendingTargetFocus, false},
		{"CALENDAR", "calendar", PendingTargetCalendar, false},
		{" Settings\n", "settings", PendingTargetSettings, false},
		{"gesturetutorial", "gestureTutorial", PendingTargetGestureTutorial, false},
		{"GESTURETUTORIAL", "gestureTutorial", PendingTargetGestureTutorial, false},
		{"Timers", "timers", PendingTargetFocus, false},
		{"unknown-page-xyz", "unknown-page-xyz", PendingTargetDefault, true},
		{"  FUTURE_TAB  ", "future_tab", PendingTargetDefault, true},
	}

	for _, tc := range cases {
		got := ResolvePendingPage(tc.raw)
		if got.Normalized != tc.wantNorm || got.Target != tc.wantTarget || got.Fallback != tc.wantFall {
			t.Errorf("ResolvePendingPage(%q) = %+v, want {Normalized:%q Target:%q Fallback:%v}",
				tc.raw, got, tc.wantNorm, tc.wantTarget, tc.wantFall)
		}
	}
}
