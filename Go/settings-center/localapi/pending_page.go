package localapi

import "strings"

// PendingPageTarget identifies the canonical destination selected by
// applyPendingPage in the Settings Center (pure routing contract, zero UI dependency).
type PendingPageTarget string

const (
	PendingTargetNone            PendingPageTarget = ""
	PendingTargetFocus           PendingPageTarget = "focus"
	PendingTargetTodos           PendingPageTarget = "todos"
	PendingTargetOverview        PendingPageTarget = "overview"
	PendingTargetGestureTutorial PendingPageTarget = "gestureTutorial"
	PendingTargetPlugins         PendingPageTarget = "plugins"
	PendingTargetExtensions      PendingPageTarget = "extensions"
	PendingTargetQuota           PendingPageTarget = "quota"
	PendingTargetMail            PendingPageTarget = "mail"
	PendingTargetCalendar        PendingPageTarget = "calendar"
	PendingTargetHydration       PendingPageTarget = "hydration"
	PendingTargetSedentary       PendingPageTarget = "sedentary"
	PendingTargetWidgets         PendingPageTarget = "widgets"
	PendingTargetNotifications   PendingPageTarget = "notifications"
	PendingTargetIsland          PendingPageTarget = "island"
	PendingTargetLayout          PendingPageTarget = "layout"
	PendingTargetMusic           PendingPageTarget = "music"
	PendingTargetAbout           PendingPageTarget = "about"
	PendingTargetSettings        PendingPageTarget = "settings"
	PendingTargetDefault         PendingPageTarget = "default"
)

// PendingPageRoute describes the resolved routing action for a pendingPage token.
type PendingPageRoute struct {
	Normalized string
	Target     PendingPageTarget
	Fallback   bool
}

// KnownPendingPageValues lists every known pendingPage token emitted by C++ island-core,
// localapi settingsFocus, quick-manage actions, and ControlCenterStartPage.
var KnownPendingPageValues = []string{
	"timers",
	"focus",
	"todos",
	"overview",
	"gestureTutorial",
	"plugins",
	"extensions",
	"quota",
	"mail",
	"calendar",
	"hydration",
	"water",
	"sedentary",
	"stand",
	"reminders",
	"widgets",
	"notifications",
	"island",
	"layout",
	"music",
	"lyrics",
	"about",
	"updates",
	"update",
	"settings",
}

// NormalizePendingPage trims whitespace and normalizes ASCII case so cross-process
// pendingPage values route deterministically. Returns "" for blank input.
func NormalizePendingPage(raw string) string {
	trimmed := strings.TrimSpace(raw)
	if trimmed == "" {
		return ""
	}
	lower := strings.ToLower(trimmed)
	if lower == "gesturetutorial" {
		return "gestureTutorial"
	}
	return lower
}

// ResolvePendingPage maps a raw pendingPage value into a canonical route target.
// Blank input returns PendingTargetNone; unknown tokens fall back to PendingTargetDefault.
func ResolvePendingPage(raw string) PendingPageRoute {
	norm := NormalizePendingPage(raw)
	if norm == "" {
		return PendingPageRoute{Normalized: "", Target: PendingTargetNone}
	}
	switch norm {
	case "timers", "focus":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetFocus}
	case "todos":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetTodos}
	case "overview":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetOverview}
	case "gestureTutorial":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetGestureTutorial}
	case "plugins":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetPlugins}
	case "extensions":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetExtensions}
	case "quota":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetQuota}
	case "mail":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetMail}
	case "calendar":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetCalendar}
	case "hydration", "water":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetHydration}
	case "sedentary", "stand", "reminders":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetSedentary}
	case "widgets":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetWidgets}
	case "notifications":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetNotifications}
	case "island":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetIsland}
	case "layout":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetLayout}
	case "music", "lyrics":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetMusic}
	case "about", "updates", "update":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetAbout}
	case "settings":
		return PendingPageRoute{Normalized: norm, Target: PendingTargetSettings}
	default:
		return PendingPageRoute{Normalized: norm, Target: PendingTargetDefault, Fallback: true}
	}
}
