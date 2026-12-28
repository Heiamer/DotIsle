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
	enumMonitorDst  *[]PhysicalMonitor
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
				primary := (info.DwFlags & monitorInfoPrimary) != 0
				*enumMonitorDst = append(*enumMonitorDst, PhysicalMonitor{
					Bounds: WorkArea{
						Left:    int(info.RcMonitor.Left),
						Top:     int(info.RcMonitor.Top),
						Right:   int(info.RcMonitor.Right),
						Bottom:  int(info.RcMonitor.Bottom),
						Primary: primary,
					},
					Work: WorkArea{
						Left:    int(info.RcWork.Left),
						Top:     int(info.RcWork.Top),
						Right:   int(info.RcWork.Right),
						Bottom:  int(info.RcWork.Bottom),
						Primary: primary,
					},
					DPI:     monitorDPI(hmon),
					Primary: primary,
				})
			}
			return 1
		})
	})
}

func enumerateMonitorWorkAreasScaled(useDIPs bool) []WorkArea {
	initEnumMonitorCallback()
	enumMonitorMu.Lock()
	var physical []PhysicalMonitor
	enumMonitorDst = &physical
	procEnumDisplayMonitors.Call(0, 0, enumMonitorCB, 0)
	enumMonitorDst = nil
	enumMonitorMu.Unlock()

	if useDIPs {
		return ConvertPhysicalMonitorsToDIPWorkAreas(physical)
	}
	areas := make([]WorkArea, 0, len(physical))
	for _, m := range physical {
		areas = append(areas, m.Work)
	}
	return areas
}

func enumerateMonitorWorkAreas() []WorkArea {
	return enumerateMonitorWorkAreasScaled(false)
}

func clampCenterPositionOnScreen(x, y, width, height int) (int, int, bool) {
	areas := enumerateMonitorWorkAreasScaled(true)
	clamped, changed := ClampWindowPosition(WindowRect{
		X:      x,
		Y:      y,
		Width:  width,
		Height: height,
	}, areas)
	return clamped.X, clamped.Y, changed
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
	procSetWindowPos.Call(hwnd, 0, uintptr(clamped.X), uintptr(clamped.Y), 0, 0, swpNoSize|swpNoZOrder|swpNoActivate)
}
