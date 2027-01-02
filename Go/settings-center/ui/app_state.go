// Shared App helpers for the page bodies: snapshot accessors, timer presentation
// (port of the timers.rs display functions) and todo list views.
package ui

// clipH is the content viewport height, set by the root view each frame so the
// deck can size its cards like the Vello clip did.
var clipH float64 = 560

// deckMinutes is the focus duration chosen on the focus card (model.rs minutes).
var deckMinutes = 25

func (a *App) widgetCount() int {
	if a.State == nil {
		return 0
	}
	list, _ := a.State["desktopWidgets"].([]any)
	return len(list)
}

func clampF32(v, lo, hi float32) float32 {
	if v < lo {
		return lo
	}
	if v > hi {
		return hi
	}
	return v
}
