package ui

import (
	"math"
	"testing"
)

func TestIslandRangeCommitValuePreservesSpringMassPrecision(t *testing.T) {
	// SpringMass range [0.3, 2.0] must preserve 0.1 step precision and never round to 0.
	cases := []struct {
		f    float64
		want float64
	}{
		{0.0, 0.3},
		{0.05, 0.4},
		{0.2941, 0.8},
		{0.5882, 1.3},
		{1.0, 2.0},
		{-0.5, 0.3},
		{1.5, 2.0},
	}
	for _, tc := range cases {
		got := islandRangeCommitValue(0.3, 2.0, tc.f)
		if math.Abs(got-tc.want) > 1e-9 {
			t.Errorf("islandRangeCommitValue(0.3, 2.0, %v) = %v, want %v", tc.f, got, tc.want)
		}
		if got < 0.3 || got > 2.0 {
			t.Errorf("SpringMass %v out of valid C++ range [0.3, 2.0]", got)
		}
	}

	// Integer sliders still round to integers within [min, max].
	if got := islandRangeCommitValue(8, 32, 0.5); got != 20 {
		t.Errorf("CapsuleCornerRadius midpoint = %v, want 20", got)
	}
	if got := islandRangeCommitValue(0, 24, 0.5); got != 12 {
		t.Errorf("MotionGap midpoint = %v, want 12", got)
	}
}

func TestHistoryOpenPayloadStructuredObject(t *testing.T) {
	p := historyOpenPayload("evt-42", "App.WeChat")
	if p["id"] != "evt-42" || p["sourceId"] != "App.WeChat" {
		t.Fatalf("historyOpenPayload = %#v, want id=evt-42 & sourceId=App.WeChat", p)
	}
	pOnlyID := historyOpenPayload("evt-42", "")
	if pOnlyID["id"] != "evt-42" {
		t.Fatalf("historyOpenPayload(id only) = %#v", pOnlyID)
	}
	if _, exists := pOnlyID["sourceId"]; exists {
		t.Fatalf("empty sourceId must be omitted: %#v", pOnlyID)
	}
}

func TestLeafUpdateActionSkippedDispatchesUpdateUnskip(t *testing.T) {
	label, cmd := leafUpdateAction("skipped")
	if label != "恢复此次更新" || cmd != "updateUnskip" {
		t.Fatalf("leafUpdateAction(skipped) = (%q, %q), want (恢复此次更新, updateUnskip)", label, cmd)
	}
}
