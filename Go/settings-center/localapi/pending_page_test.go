package localapi

import "testing"

func TestResolvePendingPageCanonicalAndAliases(t *testing.T) {
	cases := []struct {
		raw  string
		want string
	}{
		{"timers", PendingPageFocus},
		{"focus", PendingPageFocus},
		{"todos", PendingPageTodos},
		{"overview", PendingPageOverview},
		{"gestureTutorial", PendingPageGestureTutorial},
		{"gesturetutorial", PendingPageGestureTutorial},
		{"GESTURETUTORIAL", PendingPageGestureTutorial},
		{"plugins", PendingPagePlugins},
		{"extensions", PendingPageExtensions},
		{"quota", PendingPageQuota},
		{"mail", PendingPageMail},
		{"calendar", PendingPageCalendar},
		{"hydration", PendingPageHydration},
		{"water", PendingPageHydration},
		{"sedentary", PendingPageSedentary},
		{"stand", PendingPageSedentary},
		{"reminders", PendingPageSedentary},
		{"widgets", PendingPageWidgets},
		{"notifications", PendingPageNotifications},
		{"island", PendingPageIsland},
		{"layout", PendingPageLayout},
		{"music", PendingPageMusic},
		{"lyrics", PendingPageMusic},
		{"about", PendingPageAbout},
		{"updates", PendingPageAbout},
		{"update", PendingPageAbout},
		{"settings", PendingPageSettings},
		{"clipboard", PendingPageClipboard},
		{"peripherals", PendingPagePeripherals},
		{"audio", PendingPagePeripherals},
		{"bluetooth", PendingPagePeripherals},
		{"usb", PendingPagePeripherals},
		{"devices", PendingPagePeripherals},
	}
	for _, tc := range cases {
		got, ok := ResolvePendingPage(tc.raw)
		if !ok || got != tc.want {
			t.Errorf("ResolvePendingPage(%q) = (%q, %v), want (%q, true)", tc.raw, got, ok, tc.want)
		}
	}
}

func TestResolvePendingPageWhitespaceAndASCIICase(t *testing.T) {
	cases := []struct {
		raw  string
		want string
	}{
		{"  layout  ", PendingPageLayout},
		{"\tLaYoUt\r\n", PendingPageLayout},
		{"  ISLAND\t", PendingPageIsland},
		{"\n  TiMeRs ", PendingPageFocus},
		{"  WaTeR ", PendingPageHydration},
		{"  REMINDERS\n", PendingPageSedentary},
		{"  LyRiCs  ", PendingPageMusic},
		{"  UpDaTeS ", PendingPageAbout},
		{"  SeTtInGs ", PendingPageSettings},
		{"  GeStUrEtUtOrIaL ", PendingPageGestureTutorial},
	}
	for _, tc := range cases {
		got, ok := ResolvePendingPage(tc.raw)
		if !ok || got != tc.want {
			t.Errorf("ResolvePendingPage(%q) = (%q, %v), want (%q, true)", tc.raw, got, ok, tc.want)
		}
	}
}

func TestResolvePendingPageRejectsInvalidAndUnknown(t *testing.T) {
	invalid := []string{
		"",
		" ",
		"\t\r\n",
		"unknown",
		"layout/extra",
		"settings?",
		"../layout",
		"layout\x00",
		"island_settings",
		"gesture_tutorial",
		"音乐",
		"ıland",       // non-ASCII dotless i must not fold
		"\u0130sland", // Turkish capital I with dot above must not ASCII-fold
		"mus\u0130c",  // non-ASCII char
		"128",
		"135",
	}
	for _, raw := range invalid {
		got, ok := ResolvePendingPage(raw)
		if ok || got != "" {
			t.Errorf("ResolvePendingPage(%q) = (%q, %v), want (\"\", false)", raw, got, ok)
		}
	}
}
