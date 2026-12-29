package main

import (
	"math"

	"dotisle/settings/ui/core"
)

// PhysicalWorkArea 表示显示器在 Win32 物理像素坐标系下的工作区与有效 DPI。
type PhysicalWorkArea struct {
	Left    int
	Top     int
	Right   int
	Bottom  int
	DPI     uint32
	Primary bool
}

func normalizeMonitorDPI(dpi uint32) uint32 {
	if dpi < 48 || dpi > 480 {
		return 96
	}
	return dpi
}

// PhysicalWorkAreasToDIPSpace 按 MyGo 底层 dipSpace 统一最小 DPI 映射模型，
// 将多屏物理像素工作区转换为逻辑 DIP 工作区：
// origin = round(physicalOrigin * 96 / minDPI)，extent = round(physicalExtent * 96 / monitorDPI)。
func PhysicalWorkAreasToDIPSpace(monitors []PhysicalWorkArea) []WorkArea {
	if len(monitors) == 0 {
		return nil
	}
	var minDPI uint32
	for _, m := range monitors {
		if m.Right <= m.Left || m.Bottom <= m.Top {
			continue
		}
		dpi := normalizeMonitorDPI(m.DPI)
		if minDPI == 0 || dpi < minDPI {
			minDPI = dpi
		}
	}
	if minDPI == 0 {
		minDPI = 96
	}
	out := make([]WorkArea, 0, len(monitors))
	for _, m := range monitors {
		if m.Right <= m.Left || m.Bottom <= m.Top {
			continue
		}
		dpi := normalizeMonitorDPI(m.DPI)
		originX := int(math.Round(float64(m.Left) * 96.0 / float64(minDPI)))
		originY := int(math.Round(float64(m.Top) * 96.0 / float64(minDPI)))
		widthDIP := int(math.Round(float64(m.Right-m.Left) * 96.0 / float64(dpi)))
		heightDIP := int(math.Round(float64(m.Bottom-m.Top) * 96.0 / float64(dpi)))
		if widthDIP <= 0 || heightDIP <= 0 {
			continue
		}
		out = append(out, WorkArea{
			Left:    originX,
			Top:     originY,
			Right:   originX + widthDIP,
			Bottom:  originY + heightDIP,
			Primary: m.Primary,
		})
	}
	return out
}

// ClampCenterPositionInDIPSpace 先将物理工作区映射到 MyGo dipSpace，再裁剪逻辑窗口位置。
func ClampCenterPositionInDIPSpace(desired WindowRect, monitors []PhysicalWorkArea) (WindowRect, bool) {
	return ClampWindowPosition(desired, PhysicalWorkAreasToDIPSpace(monitors))
}

// WorkArea represents a monitor's usable work area in virtual screen coordinates.
type WorkArea = core.WorkArea

// WindowRect represents a top-left window position and size.
type WindowRect = core.WindowRect

// ClampWindowPosition 同时夹紧窗口的位置与宽高，确保窗口在显示器热拔插、
// 分辨率变化或高 DPI 缩放（如 1080p@150%）下完整落入可用工作区内，
// 同时保留合法的负坐标副屏位置。
func ClampWindowPosition(desired WindowRect, monitors []WorkArea) (WindowRect, bool) {
	return core.ClampWindowBounds(desired, monitors)
}

// ComputeInitialCenterBounds 为首次打开控制中心计算自适应初始宽高与最小尺寸下限。
func ComputeInitialCenterBounds(targetW, targetH int, monitors []WorkArea) (WindowRect, int, int) {
	return core.ComputeInitialWindowBounds(targetW, targetH, monitors)
}
