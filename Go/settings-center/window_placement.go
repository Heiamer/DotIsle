package main

import "dotisle/settings/ui/core"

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
