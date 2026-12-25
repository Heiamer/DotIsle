//go:build windows

package main

import (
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
	procEnumDisplayMonitors = user32Placement.NewProc("EnumDisplayMonitors")
	procGetMonitorInfoW     = user32Placement.NewProc("GetMonitorInfoW")
	procSetWindowPos        = user32Placement.NewProc("SetWindowPos")
)

const (
	monitorInfoPrimary = 0x00000001
	swpNoSize          = 0x0001
	swpNoZOrder        = 0x0004
	swpNoActivate      = 0x0010
)

func enumerateMonitorWorkAreas() []WorkArea {
	var areas []WorkArea
	cb := syscall.NewCallback(func(hmon uintptr, hdc uintptr, lprc uintptr, lparam uintptr) uintptr {
		var info winMonitorInfo
		info.CbSize = uint32(unsafe.Sizeof(info))
		r, _, _ := procGetMonitorInfoW.Call(hmon, uintptr(unsafe.Pointer(&info)))
		if r != 0 {
			areas = append(areas, WorkArea{
				Left:    int(info.RcWork.Left),
				Top:     int(info.RcWork.Top),
				Right:   int(info.RcWork.Right),
				Bottom:  int(info.RcWork.Bottom),
				Primary: (info.DwFlags & monitorInfoPrimary) != 0,
			})
		}
		return 1
	})
	procEnumDisplayMonitors.Call(0, 0, cb, 0)
	return areas
}

func clampCenterPositionOnScreen(x, y, width, height int) (int, int, bool) {
	areas := enumerateMonitorWorkAreas()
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
	nx, ny, changed := clampCenterPositionOnScreen(x, y, width, height)
	if !changed {
		return
	}
	procSetWindowPos.Call(hwnd, 0, uintptr(nx), uintptr(ny), 0, 0, swpNoSize|swpNoZOrder|swpNoActivate)
}
