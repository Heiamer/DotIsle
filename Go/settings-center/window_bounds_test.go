package main

import (
	"testing"

	"github.com/egoist/mygo"
)

func TestClampWindowBounds(t *testing.T) {
	primary := mygo.Rectangle{X: 0, Y: 0, Width: 1920, Height: 1040}
	leftMonitor := mygo.Rectangle{X: -1920, Y: 0, Width: 1920, Height: 1040}
	rightMonitor := mygo.Rectangle{X: 1920, Y: 0, Width: 1920, Height: 1040}
	compactHiDPI := mygo.Rectangle{X: 0, Y: 0, Width: 960, Height: 520}

	const minW, minH = 920, 620

	tests := []struct {
		name     string
		saved    mygo.Rectangle
		monitors []mygo.Rectangle
		want     mygo.Rectangle
		wantOK   bool
	}{
		{
			name:     "valid_position_on_primary_preserved",
			saved:    mygo.Rectangle{X: 200, Y: 120, Width: 1180, Height: 760},
			monitors: []mygo.Rectangle{primary},
			want:     mygo.Rectangle{X: 200, Y: 120, Width: 1180, Height: 760},
			wantOK:   true,
		},
		{
			name:     "valid_negative_coordinates_on_left_monitor_preserved",
			saved:    mygo.Rectangle{X: -1500, Y: 100, Width: 1180, Height: 760},
			monitors: []mygo.Rectangle{primary, leftMonitor},
			want:     mygo.Rectangle{X: -1500, Y: 100, Width: 1180, Height: 760},
			wantOK:   true,
		},
		{
			name:     "disconnected_right_secondary_monitor_clamps_to_primary",
			saved:    mygo.Rectangle{X: 2200, Y: 150, Width: 1180, Height: 760},
			monitors: []mygo.Rectangle{primary},
			want:     mygo.Rectangle{X: 740, Y: 150, Width: 1180, Height: 760},
			wantOK:   true,
		},
		{
			name:     "disconnected_left_secondary_monitor_clamps_to_primary",
			saved:    mygo.Rectangle{X: -1500, Y: 150, Width: 1180, Height: 760},
			monitors: []mygo.Rectangle{primary},
			want:     mygo.Rectangle{X: 0, Y: 150, Width: 1180, Height: 760},
			wantOK:   true,
		},
		{
			name:     "parked_offscreen_negative_coordinates_clamped_to_primary_origin",
			saved:    mygo.Rectangle{X: -21333, Y: -21333, Width: 1180, Height: 760},
			monitors: []mygo.Rectangle{primary},
			want:     mygo.Rectangle{X: 0, Y: 0, Width: 1180, Height: 760},
			wantOK:   true,
		},
		{
			name:     "partially_offscreen_right_and_bottom_clamped_inside_work_area",
			saved:    mygo.Rectangle{X: 1600, Y: 800, Width: 1180, Height: 760},
			monitors: []mygo.Rectangle{primary},
			want:     mygo.Rectangle{X: 740, Y: 280, Width: 1180, Height: 760},
			wantOK:   true,
		},
		{
			name:     "abnormally_small_dimensions_expanded_to_minimum",
			saved:    mygo.Rectangle{X: 100, Y: 100, Width: 120, Height: 80},
			monitors: []mygo.Rectangle{primary},
			want:     mygo.Rectangle{X: 100, Y: 100, Width: minW, Height: minH},
			wantOK:   true,
		},
		{
			name:     "oversized_window_shrunk_to_work_area",
			saved:    mygo.Rectangle{X: 50, Y: 50, Width: 3000, Height: 2000},
			monitors: []mygo.Rectangle{primary},
			want:     mygo.Rectangle{X: 0, Y: 0, Width: 1920, Height: 1040},
			wantOK:   true,
		},
		{
			name:     "dpi_scale_increase_shrinks_window_to_fit_logical_work_area",
			saved:    mygo.Rectangle{X: 300, Y: 200, Width: 1180, Height: 760},
			monitors: []mygo.Rectangle{compactHiDPI},
			want:     mygo.Rectangle{X: 0, Y: 0, Width: 960, Height: 520},
			wantOK:   true,
		},
		{
			name:     "disconnected_far_right_monitor_picks_nearest_remaining_monitor",
			saved:    mygo.Rectangle{X: 4100, Y: 100, Width: 1180, Height: 760},
			monitors: []mygo.Rectangle{primary, rightMonitor},
			want:     mygo.Rectangle{X: 2660, Y: 100, Width: 1180, Height: 760},
			wantOK:   true,
		},
		{
			name:     "no_active_monitors_returns_false",
			saved:    mygo.Rectangle{X: 100, Y: 100, Width: 1180, Height: 760},
			monitors: nil,
			want:     mygo.Rectangle{},
			wantOK:   false,
		},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			got, ok := clampWindowBounds(tc.saved, tc.monitors, minW, minH)
			if ok != tc.wantOK {
				t.Fatalf("clampWindowBounds ok=%v, want %v (got=%+v)", ok, tc.wantOK, got)
			}
			if got != tc.want {
				t.Fatalf("clampWindowBounds=%+v, want %+v", got, tc.want)
			}
		})
	}
}

func TestClampInitialWindowSize(t *testing.T) {
	w, h := clampInitialWindowSize(1180, 760, []mygo.Rectangle{{X: 0, Y: 0, Width: 960, Height: 540}})
	if w != 960 || h != 540 {
		t.Fatalf("expected compact cap 960x540, got %dx%d", w, h)
	}
	w2, h2 := clampInitialWindowSize(1180, 760, []mygo.Rectangle{{X: 0, Y: 0, Width: 1920, Height: 1040}})
	if w2 != 1180 || h2 != 760 {
		t.Fatalf("expected standard size 1180x760 preserved, got %dx%d", w2, h2)
	}
	w3, h3 := clampInitialWindowSize(1180, 760, nil)
	if w3 != 1180 || h3 != 760 {
		t.Fatalf("expected fallback size 1180x760 when no monitors, got %dx%d", w3, h3)
	}
}
