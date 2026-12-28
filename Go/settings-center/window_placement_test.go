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
}

func TestConvertPhysicalMonitorsToDIPWorkAreasMixedDPI(t *testing.T) {
	// 场景 1：主屏 100% (96 DPI, 0..1920) + 右副屏 200% (192 DPI, 1920..5760)
	// 旧实现错误地将右副屏 Left=1920 除以 2.0 得到 960，导致与主屏重叠！
	monitors := []PhysicalMonitor{
		{
			Bounds:  WorkArea{Left: 0, Top: 0, Right: 1920, Bottom: 1080, Primary: true},
			Work:    WorkArea{Left: 0, Top: 0, Right: 1920, Bottom: 1040, Primary: true},
			DPI:     96,
			Primary: true,
		},
		{
			Bounds:  WorkArea{Left: 1920, Top: 0, Right: 5760, Bottom: 2160},
			Work:    WorkArea{Left: 1920, Top: 0, Right: 5760, Bottom: 2100},
			DPI:     192,
			Primary: false,
		},
	}
	dips := ConvertPhysicalMonitorsToDIPWorkAreas(monitors)
	if len(dips) != 2 {
		t.Fatalf("expected 2 DIP work areas, got %d", len(dips))
	}
	if dips[0].Left != 0 || dips[0].Right != 1920 || dips[0].Bottom != 1040 {
		t.Fatalf("primary DIP area mismatch: %+v", dips[0])
	}
	// 右副屏原点按 minDPI=96 锚定在 X=1920，宽 3840px / 2 = 1920 DIP -> [1920, 3840)，绝不与主屏重叠
	if dips[1].Left != 1920 || dips[1].Right != 3840 || dips[1].Bottom != 1050 {
		t.Fatalf("secondary 200%% DPI area distorted: %+v", dips[1])
	}
	// 位于右副屏的窗口在混合 DPI 下保持原位不被错误拉回主屏
	winOnRight := WindowRect{X: 2100, Y: 100, Width: 1200, Height: 800}
	got, changed := ClampWindowPosition(winOnRight, dips)
	if changed || got != winOnRight {
		t.Fatalf("mixed-DPI secondary window distorted: got %+v (changed=%v)", got, changed)
	}

	// 场景 2：左负坐标副屏 150% (144 DPI, -2560..0) + 主屏 100% (96 DPI, 0..1920)
	negMonitors := []PhysicalMonitor{
		{
			Bounds:  WorkArea{Left: 0, Top: 0, Right: 1920, Bottom: 1080, Primary: true},
			Work:    WorkArea{Left: 0, Top: 0, Right: 1920, Bottom: 1040, Primary: true},
			DPI:     96,
			Primary: true,
		},
		{
			Bounds: WorkArea{Left: -2560, Top: 0, Right: 0, Bottom: 1440},
			Work:   WorkArea{Left: -2560, Top: 0, Right: 0, Bottom: 1400},
			DPI:    144,
		},
	}
	negDips := ConvertPhysicalMonitorsToDIPWorkAreas(negMonitors)
	if len(negDips) != 2 {
		t.Fatalf("expected 2 DIP work areas for negative monitor, got %d", len(negDips))
	}
	// 左屏原点 -2560 (minDPI=96)，宽度 2560/1.5 = 1707 -> Right = -853 < 0，绝不侵入主屏
	if negDips[1].Left != -2560 || negDips[1].Right >= 0 {
		t.Fatalf("negative mixed-DPI left monitor overlapped primary: %+v", negDips[1])
	}
}
