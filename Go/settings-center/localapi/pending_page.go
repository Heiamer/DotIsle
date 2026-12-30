package localapi

import "strings"

// Canonical cross-process pendingPage route identifiers shared between native
// island-core requests and the Go settings-center router.
const (
	PendingPageFocus           = "focus"
	PendingPageTodos           = "todos"
	PendingPageOverview        = "overview"
	PendingPageGestureTutorial = "gestureTutorial"
	PendingPagePlugins         = "plugins"
	PendingPageExtensions      = "extensions"
	PendingPageQuota           = "quota"
	PendingPageMail            = "mail"
	PendingPageCalendar        = "calendar"
	PendingPageHydration       = "hydration"
	PendingPageSedentary       = "sedentary"
	PendingPageWidgets         = "widgets"
	PendingPageNotifications   = "notifications"
	PendingPageIsland          = "island"
	PendingPageLayout          = "layout"
	PendingPageMusic           = "music"
	PendingPageAbout           = "about"
	PendingPageSettings        = "settings"
	PendingPageClipboard       = "clipboard"
	PendingPagePeripherals     = "peripherals"
)

var pendingPageTargets = map[string]string{
	"timers":          PendingPageFocus,
	"focus":           PendingPageFocus,
	"todos":           PendingPageTodos,
	"overview":        PendingPageOverview,
	"gesturetutorial": PendingPageGestureTutorial,
	"plugins":         PendingPagePlugins,
	"extensions":      PendingPageExtensions,
	"quota":           PendingPageQuota,
	"mail":            PendingPageMail,
	"calendar":        PendingPageCalendar,
	"hydration":       PendingPageHydration,
	"water":           PendingPageHydration,
	"sedentary":       PendingPageSedentary,
	"stand":           PendingPageSedentary,
	"reminders":       PendingPageSedentary,
	"widgets":         PendingPageWidgets,
	"notifications":   PendingPageNotifications,
	"island":          PendingPageIsland,
	"layout":          PendingPageLayout,
	"music":           PendingPageMusic,
	"lyrics":          PendingPageMusic,
	"about":           PendingPageAbout,
	"updates":         PendingPageAbout,
	"update":          PendingPageAbout,
	"settings":        PendingPageSettings,
	"clipboard":       PendingPageClipboard,
	"peripherals":     PendingPagePeripherals,
	"audio":           PendingPagePeripherals,
	"bluetooth":       PendingPagePeripherals,
	"usb":             PendingPagePeripherals,
	"devices":         PendingPagePeripherals,
}

func asciiLower(s string) string {
	var b strings.Builder
	for i := 0; i < len(s); i++ {
		c := s[i]
		if c >= 'A' && c <= 'Z' {
			if b.Len() == 0 {
				b.Grow(len(s))
				b.WriteString(s[:i])
			}
			b.WriteByte(c + ('a' - 'A'))
		} else if b.Len() > 0 {
			b.WriteByte(c)
		}
	}
	if b.Len() == 0 {
		return s
	}
	return b.String()
}

// ResolvePendingPage normalizes a cross-process pendingPage token by trimming
// leading/trailing whitespace and performing ASCII case-insensitive lookup
// across all known targets and aliases. Unknown or empty inputs return ("", false)
// so callers can explicitly apply their fallback route.
func ResolvePendingPage(raw string) (string, bool) {
	trimmed := strings.TrimSpace(raw)
	if trimmed == "" {
		return "", false
	}
	target, ok := pendingPageTargets[asciiLower(trimmed)]
	if !ok {
		return "", false
	}
	return target, true
}
