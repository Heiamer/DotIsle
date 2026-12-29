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

func TestPhysicalWorkAreasToDIPSpaceMixedDPIAndNegativeMonitors(t *testing.T) {
	t.Run("100 percent primary plus 200 percent right secondary has zero overlap and zero truncation", func(t *testing.T) {
		physical := []PhysicalWorkArea{
			{Left: 0, Top: 0, Right: 1920, Bottom: 1080, DPI: 96, Primary: true},
			{Left: 1920, Top: 0, Right: 5760, Bottom: 2160, DPI: 192, Primary: false},
		}
		dips := PhysicalWorkAreasToDIPSpace(physical)
		if len(dips) != 2 {
			t.Fatalf("expected 2 DIP work areas, got %d", len(dips))
		}
		wantPrimary := WorkArea{Left: 0, Top: 0, Right: 1920, Bottom: 1080, Primary: true}
		wantRight := WorkArea{Left: 1920, Top: 0, Right: 3840, Bottom: 1080, Primary: false}
		if dips[0] != wantPrimary || dips[1] != wantRight {
			t.Fatalf("got %+v, want [%+v %+v]", dips, wantPrimary, wantRight)
		}
		// 位于右侧 4K 200% 副屏右半区的窗口必须以 0 DIP 误差原位恢复，不被截断或弹回主屏。
		desired := WindowRect{X: 2800, Y: 140, Width: 960, Height: 640}
		got, changed := ClampCenterPositionInDIPSpace(desired, physical)
		if changed || got != desired {
			t.Fatalf("expected 0 DIP error on right 200%% monitor, got %+v (changed=%v)", got, changed)
		}
	})

	t.Run("100 percent primary plus 200 percent left negative secondary matches MyGo dipSpace", func(t *testing.T) {
		physical := []PhysicalWorkArea{
			{Left: 0, Top: 0, Right: 1920, Bottom: 1080, DPI: 96, Primary: true},
			{Left: -3840, Top: 0, Right: 0, Bottom: 2160, DPI: 192, Primary: false},
		}
		dips := PhysicalWorkAreasToDIPSpace(physical)
		wantLeft := WorkArea{Left: -3840, Top: 0, Right: -1920, Bottom: 1080, Primary: false}
		if len(dips) != 2 || dips[1] != wantLeft {
			t.Fatalf("left negative 200%% monitor dipSpace=%+v, want %+v", dips, wantLeft)
		}
		desired := WindowRect{X: -3200, Y: 120, Width: 960, Height: 640}
		got, changed := ClampCenterPositionInDIPSpace(desired, physical)
		if changed || got != desired {
			t.Fatalf("expected 0 DIP error on left negative 200%% monitor, got %+v (changed=%v)", got, changed)
		}
	})

	t.Run("125 percent primary plus 150 percent right secondary aligns without overlap", func(t *testing.T) {
		physical := []PhysicalWorkArea{
			{Left: 0, Top: 0, Right: 1920, Bottom: 1080, DPI: 120, Primary: true},
			{Left: 1920, Top: 0, Right: 4480, Bottom: 1440, DPI: 144, Primary: false},
		}
		dips := PhysicalWorkAreasToDIPSpace(physical)
		wantPrimary := WorkArea{Left: 0, Top: 0, Right: 1536, Bottom: 864, Primary: true}
		wantRight := WorkArea{Left: 1536, Top: 0, Right: 3243, Bottom: 960, Primary: false}
		if len(dips) != 2 || dips[0] != wantPrimary || dips[1] != wantRight {
			t.Fatalf("125%%+150%% dipSpace=%+v, want [%+v %+v]", dips, wantPrimary, wantRight)
		}
		desired := WindowRect{X: 2000, Y: 100, Width: 960, Height: 640}
		got, changed := ClampCenterPositionInDIPSpace(desired, physical)
		if changed || got != desired {
			t.Fatalf("expected 0 DIP error on 150%% secondary, got %+v (changed=%v)", got, changed)
		}
	})

	t.Run("100 percent primary plus 200 percent top negative secondary preserves placement", func(t *testing.T) {
		physical := []PhysicalWorkArea{
			{Left: 0, Top: 0, Right: 1920, Bottom: 1080, DPI: 96, Primary: true},
			{Left: 0, Top: -2160, Right: 3840, Bottom: 0, DPI: 192, Primary: false},
		}
		dips := PhysicalWorkAreasToDIPSpace(physical)
		wantTop := WorkArea{Left: 0, Top: -2160, Right: 1920, Bottom: -1080, Primary: false}
		if len(dips) != 2 || dips[1] != wantTop {
			t.Fatalf("top negative 200%% dipSpace=%+v, want %+v", dips, wantTop)
		}
		desired := WindowRect{X: 400, Y: -1900, Width: 960, Height: 640}
		got, changed := ClampCenterPositionInDIPSpace(desired, physical)
		if changed || got != desired {
			t.Fatalf("expected 0 DIP error on top negative 200%% monitor, got %+v (changed=%v)", got, changed)
		}
	})
}
