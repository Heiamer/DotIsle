// Regression tests for the square dynamic island: a stored JSON null means
// "automatic" for every island key, including plain (non Motion/Spring) ones.
// The retired "胶囊圆角" slider used to display that null as 0 and commit it,
// which squared the collapsed capsule.
package ui

import "testing"

func TestIslandNullSettingFallsBackToItsDefault(t *testing.T) {
	a := newTestApp(t)
	a.State["settings"] = map[string]any{
		"CapsuleCornerRadius": nil,
		"IslandSizeMode":      "Classic",
		"Motion": map[string]any{
			"Radius": float64(24),
			"Gap":    nil,
		},
	}
	if got := a.islandFloat("CapsuleCornerRadius", 20); got != 20 {
		t.Fatalf("CapsuleCornerRadius = %v, want the automatic default 20 (null must not read as 0)", got)
	}
	if got := a.islandFloat("MotionRadius", 30); got != 24 {
		t.Fatalf("MotionRadius = %v, want stored 24", got)
	}
	if got := a.islandFloat("MotionGap", 8); got != 8 {
		t.Fatalf("MotionGap = %v, want default 8 for a nested null", got)
	}
	if got := a.islandFloat("CapsuleCornerRadius", 20); got <= 0 {
		t.Fatalf("a zero capsule radius would paint the square island: %v", got)
	}
	// An explicit in-range value still wins over the default.
	a.State["settings"].(map[string]any)["CapsuleCornerRadius"] = float64(8)
	if got := a.islandFloat("CapsuleCornerRadius", 20); got != 8 {
		t.Fatalf("CapsuleCornerRadius = %v, want explicit 8", got)
	}
}
