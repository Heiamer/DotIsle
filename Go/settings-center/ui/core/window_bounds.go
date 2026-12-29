package core

const (
	// DefaultMinWindowW 与 DefaultMinWindowH 定义控制中心可缩放窗口的安全最小逻辑尺寸（DIP）。
	DefaultMinWindowW = 800
	DefaultMinWindowH = 600
	// SidebarFoldWidth 定义触发侧边栏自动折叠为 56 DIP 图标轨的窗口宽度断点。
	SidebarFoldWidth float32 = 1000
)

// WorkArea 表示显示器在虚拟屏幕坐标系（物理像素或 DIP）下的可用工作区。
type WorkArea struct {
	Left    int
	Top     int
	Right   int
	Bottom  int
	Primary bool
}

// Valid 返回工作区是否具备正宽高。
func (w WorkArea) Valid() bool {
	return w.Right > w.Left && w.Bottom > w.Top
}

// Width 返回工作区宽度。
func (w WorkArea) Width() int {
	return w.Right - w.Left
}

// Height 返回工作区高度。
func (w WorkArea) Height() int {
	return w.Bottom - w.Top
}

// WindowRect 表示窗口左上角坐标及宽高。
type WindowRect struct {
	X      int
	Y      int
	Width  int
	Height int
}

func rectIntersectionArea(r WindowRect, wa WorkArea) int64 {
	if r.Width <= 0 || r.Height <= 0 || !wa.Valid() {
		return 0
	}
	l := max(r.X, wa.Left)
	t := max(r.Y, wa.Top)
	ri := min(r.X+r.Width, wa.Right)
	b := min(r.Y+r.Height, wa.Bottom)
	if ri <= l || b <= t {
		return 0
	}
	return int64(ri-l) * int64(b-t)
}

// ClampWindowBounds 同时夹紧窗口的位置与宽高，确保窗口完整落入最佳匹配显示器或主显示器的可用工作区内。
// 兼容负坐标副屏、显示器热拔插以及 1080p@150% DPI（逻辑工作区约 1280x672）等高缩放场景。
func ClampWindowBounds(desired WindowRect, monitors []WorkArea) (WindowRect, bool) {
	if desired.Width <= 0 || desired.Height <= 0 || len(monitors) == 0 {
		return desired, false
	}

	var bestOverlap *WorkArea
	var bestArea int64
	var primary *WorkArea

	for i := range monitors {
		m := &monitors[i]
		if !m.Valid() {
			continue
		}
		if m.Primary && primary == nil {
			primary = m
		}
		if area := rectIntersectionArea(desired, *m); area > bestArea {
			bestArea = area
			bestOverlap = m
		}
	}
	if primary == nil {
		for i := range monitors {
			if monitors[i].Valid() {
				primary = &monitors[i]
				break
			}
		}
	}
	if primary == nil {
		return desired, false
	}

	// 若窗口完全离屏（例如副屏拔出或首次无有效坐标），按主屏工作区收缩宽高并居中。
	if bestOverlap == nil || bestArea == 0 {
		wa := *primary
		w := min(desired.Width, wa.Width())
		h := min(desired.Height, wa.Height())
		x := wa.Left + (wa.Width()-w)/2
		y := wa.Top + (wa.Height()-h)/2
		out := WindowRect{X: x, Y: y, Width: w, Height: h}
		return out, out != desired
	}

	// 否则按最佳重叠显示器工作区双向夹紧宽高与坐标，支持负坐标左/上副屏。
	wa := *bestOverlap
	w := min(desired.Width, wa.Width())
	h := min(desired.Height, wa.Height())
	maxX := max(wa.Left, wa.Right-w)
	maxY := max(wa.Top, wa.Bottom-h)
	clampedX := min(max(desired.X, wa.Left), maxX)
	clampedY := min(max(desired.Y, wa.Top), maxY)
	out := WindowRect{X: clampedX, Y: clampedY, Width: w, Height: h}
	return out, out != desired
}

// ComputeInitialWindowBounds 为首次创建控制中心窗口计算自适应宽高与安全最小尺寸约束。
// 默认目标为 targetW x targetH，若主屏工作区更小则按工作区自动收缩，且 MinWidth/MinHeight 不超过初始尺寸。
func ComputeInitialWindowBounds(targetW, targetH int, monitors []WorkArea) (rect WindowRect, minW, minH int) {
	minW = min(DefaultMinWindowW, targetW)
	minH = min(DefaultMinWindowH, targetH)
	if len(monitors) == 0 {
		return WindowRect{Width: targetW, Height: targetH}, minW, minH
	}
	var primary *WorkArea
	for i := range monitors {
		if !monitors[i].Valid() {
			continue
		}
		if monitors[i].Primary {
			primary = &monitors[i]
			break
		}
		if primary == nil {
			primary = &monitors[i]
		}
	}
	if primary == nil {
		return WindowRect{Width: targetW, Height: targetH}, minW, minH
	}
	wa := *primary
	w := min(targetW, wa.Width())
	h := min(targetH, wa.Height())
	if w < 320 {
		w = min(targetW, max(320, wa.Width()))
	}
	if h < 240 {
		h = min(targetH, max(240, wa.Height()))
	}
	minW = min(minW, w)
	minH = min(minH, h)
	x := wa.Left + (wa.Width()-w)/2
	y := wa.Top + (wa.Height()-h)/2
	return WindowRect{X: x, Y: y, Width: w, Height: h}, minW, minH
}

// ShouldFoldSidebar 判定控制中心侧边栏是否应折叠为 56 DIP 图标轨。
func ShouldFoldSidebar(windowWidth float32, userFolded bool) bool {
	if userFolded {
		return true
	}
	return windowWidth > 0 && windowWidth < SidebarFoldWidth
}
