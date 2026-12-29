package main

import "testing"

func TestClampWindowPosition(t *testing.T) {
	primary := WorkArea{Left: 0, Top: 0, Right: 1920, Bottom: 1040, Primary: true}
	leftNeg := WorkArea{Left: -1920, Top: 0, Right: 0, Bottom: 1040, Primary: false}
	topNeg := WorkArea{Left: 0, Top: -1080, Right: 1920, Bottom: 0, Primary: false}

	t.Run("preserves valid primary placement", func(t *testing.T) {
		in := WindowRect{X: 300, Y: 120, Width: 960, Height: 640}
		got, changed := ClampWindowPosition(in, []WorkArea{primary})
		if changed || got != in {
			t.Fatalf("expected unchanged %+v, got %+v (changed=%v)", in, got, changed)
		}
	})

	t.Run("preserves valid negative coordinate left monitor placement", func(t *testing.T) {
		in := WindowRect{X: -1400, Y: 150, Width: 960, Height: 640}
		got, changed := ClampWindowPosition(in, []WorkArea{primary, leftNeg})
		if changed || got != in {
			t.Fatalf("expected negative left monitor preserved %+v, got %+v (changed=%v)", in, got, changed)
		}
	})

	t.Run("preserves valid negative coordinate top monitor placement", func(t *testing.T) {
		in := WindowRect{X: 200, Y: -900, Width: 960, Height: 640}
		got, changed := ClampWindowPosition(in, []WorkArea{primary, topNeg})
		if changed || got != in {
			t.Fatalf("expected negative top monitor preserved %+v, got %+v (changed=%v)", in, got, changed)
		}
	})

	t.Run("unplugged right monitor centers on primary", func(t *testing.T) {
		in := WindowRect{X: 2400, Y: 180, Width: 960, Height: 640}
		got, changed := ClampWindowPosition(in, []WorkArea{primary})
		if !changed {
			t.Fatalf("expected changed=true for off-screen unplugged monitor")
		}
		if got.X != (1920-960)/2 || got.Y != (1040-640)/2 {
			t.Fatalf("expected centered on primary (480,200), got (%d,%d)", got.X, got.Y)
		}
	})

	t.Run("unplugged left negative monitor centers on primary", func(t *testing.T) {
		in := WindowRect{X: -1500, Y: 100, Width: 960, Height: 640}
		got, changed := ClampWindowPosition(in, []WorkArea{primary})
		if !changed {
			t.Fatalf("expected changed=true when left negative monitor is unplugged")
		}
		if got.X < primary.Left || got.X+got.Width > primary.Right || got.Y < primary.Top || got.Y+got.Height > primary.Bottom {
			t.Fatalf("clamped rect %+v still outside primary %+v", got, primary)
		}
	})

	t.Run("shrunk resolution or higher DPI clamps partially off-screen window inside work area", func(t *testing.T) {
		smallPrimary := WorkArea{Left: 0, Top: 0, Right: 1280, Bottom: 720, Primary: true}
		in := WindowRect{X: 900, Y: 400, Width: 960, Height: 640}
		got, changed := ClampWindowPosition(in, []WorkArea{smallPrimary})
		if !changed {
			t.Fatalf("expected changed=true after resolution shrink")
		}
		if got.X != 1280-960 || got.Y != 720-640 {
			t.Fatalf("expected clamped to (320,80), got (%d,%d)", got.X, got.Y)
		}
	})

	t.Run("empty monitor list returns unchanged without fabricating coordinates", func(t *testing.T) {
		in := WindowRect{X: 2400, Y: 180, Width: 960, Height: 640}
		got, changed := ClampWindowPosition(in, nil)
		if changed || got != in {
			t.Fatalf("expected unchanged when monitor list is empty, got %+v (changed=%v)", got, changed)
		}
	})

	t.Run("1080p at 150 percent DPI shrinks window height to fit 1280x672 work area", func(t *testing.T) {
		laptop150 := WorkArea{Left: 0, Top: 0, Right: 1280, Bottom: 672, Primary: true}
		in := WindowRect{X: 30, Y: 10, Width: 1220, Height: 760}
		got, changed := ClampWindowPosition(in, []WorkArea{laptop150})
		if !changed {
			t.Fatalf("expected changed=true when height 760 exceeds 672 work area")
		}
		if got.Height > laptop150.Height() || got.Y < laptop150.Top || got.Y+got.Height > laptop150.Bottom {
			t.Fatalf("clamped rect %+v still exceeds 1280x672 work area", got)
		}
	})
}

func TestComputeInitialCenterBounds(t *testing.T) {
	laptop150 := WorkArea{Left: 0, Top: 0, Right: 1280, Bottom: 672, Primary: true}
	rect, minW, minH := ComputeInitialCenterBounds(1220, 760, []WorkArea{laptop150})
	if rect.Height > 672 || rect.Width > 1280 {
		t.Fatalf("expected initial bounds to fit 1280x672, got %+v", rect)
	}
	if minW > rect.Width || minH > rect.Height {
		t.Fatalf("expected min bounds (%dx%d) <= initial (%dx%d)", minW, minH, rect.Width, rect.Height)
	}
}
