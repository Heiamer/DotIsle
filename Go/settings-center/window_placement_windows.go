//go:build windows

package main

import (
	"sync"
	"syscall"
	"unsafe"

	"golang.org/x/sys/windows"
)

type winRect struct {
	Left   int32
	Top    int32
	Right  int32
	Bottom int32
}

type winMonitorInfo struct {
	CbSize    uint32
	RcMonitor winRect
	RcWork    winRect
	DwFlags   uint32
}

var (
	user32Placement         = windows.NewLazySystemDLL("user32.dll")
	shcorePlacement         = windows.NewLazySystemDLL("shcore.dll")
	procEnumDisplayMonitors = user32Placement.NewProc("EnumDisplayMonitors")
	procGetMonitorInfoW     = user32Placement.NewProc("GetMonitorInfoW")
	procGetWindowRect       = user32Placement.NewProc("GetWindowRect")
	procSetWindowPos        = user32Placement.NewProc("SetWindowPos")
	procGetDpiForMonitor    = shcorePlacement.NewProc("GetDpiForMonitor")

	enumMonitorMu   sync.Mutex
	enumMonitorOnce sync.Once
	enumMonitorCB   uintptr
	enumMonitorDst  *[]PhysicalWorkArea
)

const (
	monitorInfoPrimary = 0x00000001
	mdtEffectiveDPI    = 0
	swpNoSize          = 0x0001
	swpNoZOrder        = 0x0004
	swpNoActivate      = 0x0010
)

func monitorDPI(hmon uintptr) uint32 {
	var dpiX, dpiY uint32
	if err := procGetDpiForMonitor.Find(); err == nil {
		hr, _, _ := procGetDpiForMonitor.Call(hmon, mdtEffectiveDPI, uintptr(unsafe.Pointer(&dpiX)), uintptr(unsafe.Pointer(&dpiY)))
		if hr == 0 && dpiX >= 48 && dpiX <= 480 {
			return dpiX
		}
	}
	return 96
}

func initEnumMonitorCallback() {
	enumMonitorOnce.Do(func() {
		enumMonitorCB = syscall.NewCallback(func(hmon uintptr, hdc uintptr, lprc uintptr, lparam uintptr) uintptr {
			if enumMonitorDst == nil {
				return 1
			}
			var info winMonitorInfo
			info.CbSize = uint32(unsafe.Sizeof(info))
			r, _, _ := procGetMonitorInfoW.Call(hmon, uintptr(unsafe.Pointer(&info)))
			if r != 0 {
				*enumMonitorDst = append(*enumMonitorDst, PhysicalWorkArea{
					Left:    int(info.RcWork.Left),
					Top:     int(info.RcWork.Top),
					Right:   int(info.RcWork.Right),
					Bottom:  int(info.RcWork.Bottom),
					DPI:     monitorDPI(hmon),
					Primary: (info.DwFlags & monitorInfoPrimary) != 0,
				})
			}
			return 1
		})
	})
}

func enumeratePhysicalMonitorWorkAreas() []PhysicalWorkArea {
	initEnumMonitorCallback()
	enumMonitorMu.Lock()
	defer enumMonitorMu.Unlock()
	var areas []PhysicalWorkArea
	enumMonitorDst = &areas
	defer func() {
		enumMonitorDst = nil
	}()
	procEnumDisplayMonitors.Call(0, 0, enumMonitorCB, 0)
	return areas
}

func enumerateMonitorWorkAreasScaled(useDIPs bool) []WorkArea {
	physical := enumeratePhysicalMonitorWorkAreas()
	if useDIPs {
		return PhysicalWorkAreasToDIPSpace(physical)
	}
	areas := make([]WorkArea, 0, len(physical))
	for _, m := range physical {
		areas = append(areas, WorkArea{
			Left:    m.Left,
			Top:     m.Top,
			Right:   m.Right,
			Bottom:  m.Bottom,
			Primary: m.Primary,
		})
	}
	return areas
}

func enumerateMonitorWorkAreas() []WorkArea {
	return enumerateMonitorWorkAreasScaled(false)
}

func clampCenterBoundsOnScreen(x, y, width, height int, hasPosition bool) (WindowRect, int, int, bool) {
	areas := enumerateMonitorWorkAreasScaled(true)
	if !hasPosition {
		rect, minW, minH := ComputeInitialCenterBounds(width, height, areas)
		return rect, minW, minH, len(areas) > 0
	}
	_, minW, minH := ComputeInitialCenterBounds(width, height, areas)
	clamped, changed := ClampWindowPosition(WindowRect{
		X:      x,
		Y:      y,
		Width:  width,
		Height: height,
	}, areas)
	minW = min(minW, clamped.Width)
	minH = min(minH, clamped.Height)
	return clamped, minW, minH, changed
}

func moveWindowIfOffscreen(hwnd uintptr, x, y, width, height int) {
	if hwnd == 0 {
		return
	}
	var rc winRect
	if r, _, _ := procGetWindowRect.Call(hwnd, uintptr(unsafe.Pointer(&rc))); r != 0 {
		x = int(rc.Left)
		y = int(rc.Top)
		width = int(rc.Right - rc.Left)
		height = int(rc.Bottom - rc.Top)
	}
	areas := enumerateMonitorWorkAreas()
	clamped, changed := ClampWindowPosition(WindowRect{
		X:      x,
		Y:      y,
		Width:  width,
		Height: height,
	}, areas)
	if !changed {
		return
	}
	flags := uintptr(swpNoZOrder | swpNoActivate)
	if clamped.Width == width && clamped.Height == height {
		flags |= swpNoSize
	}
	procSetWindowPos.Call(hwnd, 0, uintptr(clamped.X), uintptr(clamped.Y), uintptr(clamped.Width), uintptr(clamped.Height), flags)
}
