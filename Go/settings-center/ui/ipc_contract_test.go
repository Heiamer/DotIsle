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

func TestApplyCommandReplyModuleApplyExitContractAndMerge(t *testing.T) {
	a := &App{State: map[string]any{}}

	// 1. moduleApply with shouldExitForApply == false must NOT quit, and must merge module snapshots.
	modMgmt := map[string]any{"status": "idle", "pendingCount": float64(0)}
	modVers := map[string]any{"core": "6.0.0"}
	shouldQuit := a.applyCommandReply("moduleApply", map[string]any{
		"success":            true,
		"shouldExitForApply": false,
		"message":            "当前没有待重启应用的模块",
		"moduleManagement":   modMgmt,
		"moduleVersions":     modVers,
	}, nil)
	if shouldQuit {
		t.Fatalf("moduleApply with shouldExitForApply=false must not request app quit")
	}
	if a.State["moduleManagement"] == nil || a.State["moduleVersions"] == nil {
		t.Fatalf("expected moduleManagement and moduleVersions merged into App.State, got %#v", a.State)
	}

	// 2. moduleApply with missing shouldExitForApply must NOT quit.
	if a.applyCommandReply("moduleApply", map[string]any{"success": true}, nil) {
		t.Fatalf("moduleApply with missing shouldExitForApply must not request app quit")
	}

	// 3. moduleApply with shouldExitForApply == true must return true to trigger quit.
	if !a.applyCommandReply("moduleApply", map[string]any{
		"success":            true,
		"shouldExitForApply": true,
		"moduleManagement":   map[string]any{"status": "applying"},
		"moduleVersions":     map[string]any{"core": "6.0.1"},
	}, nil) {
		t.Fatalf("moduleApply with shouldExitForApply=true must request app quit")
	}

	// 4. Failed moduleApply must NOT quit, yet still merges latest moduleManagement/moduleVersions.
	if a.applyCommandReply("moduleApply", map[string]any{
		"success":            false,
		"shouldExitForApply": true,
		"message":            "无法启动模块安装助手",
		"moduleManagement":   map[string]any{"status": "failed"},
		"moduleVersions":     map[string]any{"core": "6.0.0"},
	}, nil) {
		t.Fatalf("failed moduleApply must never request app quit")
	}
	if mm, _ := a.State["moduleManagement"].(map[string]any); mm["status"] != "failed" {
		t.Fatalf("expected failure reply to update moduleManagement, got %#v", a.State["moduleManagement"])
	}
}

func TestHourlyUsage60Parses24HourBuckets(t *testing.T) {
	hourlyActive := make([]any, 24)
	hourlyFocus := make([]any, 24)
	for i := 0; i < 24; i++ {
		hourlyActive[i] = float64(i * 1000)
		hourlyFocus[i] = float64(i * 500)
	}
	a := &App{
		State: map[string]any{
			"screenTime": map[string]any{
				"hourlyActive": hourlyActive,
				"hourlyFocus":  hourlyFocus,
			},
		},
	}
	active, focus := a.hourlyUsage60()
	if active[14] != 14000 || focus[14] != 7000 || active[23] != 23000 || focus[0] != 0 {
		t.Fatalf("unexpected hourlyUsage60 output: active[14]=%v focus[14]=%v active[23]=%v", active[14], focus[14], active[23])
	}
}
