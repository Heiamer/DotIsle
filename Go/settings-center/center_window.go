package main

import (
	"fmt"
	"log"
	"runtime"
	"runtime/debug"
	"sync/atomic"
	"time"
	"unsafe"

	"dotisle/settings/ui"
	"github.com/egoist/mygo"
	"golang.org/x/sys/windows"
)

const centerWindowGrace = 3 * time.Second

// centerWindow owns only the native window and its renderer, on the UI thread.
type centerWindow struct {
	app                *ui.App
	position           mygo.Rectangle
	hasPosition, ready bool
	hideGeneration     uint64
	release            *time.Timer
	allowIdleExit      atomic.Bool
	idleExit           bool
	released           bool
	gpuAlert           bool
	onVisibility       func(bool)
}

func (c *centerWindow) AllowIdleExit() bool {
	return c != nil && c.allowIdleExit.Load()
}

func (c *centerWindow) SetAllowIdleExit(v bool) {
	if c != nil {
		c.allowIdleExit.Store(v)
	}
}

func (c *centerWindow) notifyVisibility(visible bool) {
	if c.onVisibility != nil {
		c.onVisibility(visible)
	}
}

func (c *centerWindow) show() {
	if c.idleExit || c.gpuAlert {
		return
	}
	if win := c.app.Win; win != nil {
		if !c.ready {
			return // let the first native frame show the newly created window
		}
		if win.IsMinimized() {
			win.Restore()
		}
		bounds := win.Bounds()
		moveWindowIfOffscreen(win.NativeHandle(), bounds.X, bounds.Y, bounds.Width, bounds.Height)
		win.Show()
		c.notifyVisibility(true)
		c.ackShown()
		return
	}
	ui.RegisterFonts()
	startupMark("fonts")
	c.released = false
	content, err := ui.HardwareContent(c.app.View, c.hardwareFailure, nil)
	if err != nil {
		c.hardwareFailure(err)
		return
	}
	c.app.BeginCenterVisit()
	c.notifyVisibility(true)
	width, height := ui.WindowW, ui.WindowH
	if c.app.Shell60 {
		width, height = ui.WindowW60, ui.WindowH60
	}
	if c.hasPosition && c.position.Width > 0 && c.position.Height > 0 {
		width, height = c.position.Width, c.position.Height
	}
	bounds, minW, minH, hasWorkArea := clampCenterBoundsOnScreen(c.position.X, c.position.Y, width, height, c.hasPosition)
	options := mygo.WindowOptions{
		Title:             "点屿 · 控制中心",
		Width:             bounds.Width,
		Height:            bounds.Height,
		MinWidth:          minW,
		MinHeight:         minH,
		DisableResize:     false,
		DisableMaximize:   false,
		DisableFullScreen: true,
		Frameless:         true,
		Vibrancy:          mygo.VibrancyMica,
		BackgroundColor:   "transparent",
		Content:           content,
	}
	if c.hasPosition || hasWorkArea {
		options.X, options.Y = bounds.X, bounds.Y
	}
	win := mygo.NewWindow(options)
	c.app.Win = win
	c.ready = false
	startupMark("window")
	win.OnReadyToShow(func() {
		c.ready = true
		startupMark("first-frame")
		if err := win.SetIcon(ui.AppIcon); err != nil {
			log.Printf("window icon: %v", err)
		}
		// The first frame is about to be presented. Only acknowledge once the
		// window is really on screen; a hidden warm process never gets here.
		c.ackShown()
	})
	win.OnClose(func(e *mygo.CloseEvent) {
		e.PreventDefault()
		win.Hide()
	})
	win.OnShow(func() {
		c.cancelRelease()
		c.app.BeginCenterVisit()
		c.notifyVisibility(true)
		c.ackShown()
	})
	win.OnHide(func() {
		c.position, c.hasPosition = win.Bounds(), true
		c.app.EndCenterVisit()
		c.notifyVisibility(false)
		c.cancelRelease()
		generation := c.hideGeneration
		c.release = time.AfterFunc(centerWindowGrace, func() {
			mygo.RunOnMain(func() {
				if c.hideGeneration != generation || c.app.Win != win || win.IsVisible() {
					return
				}
				c.release = nil
				// Recreating a hardware window on every visit can accumulate driver
				// events. Resident centers reuse one hidden window. MyGo trims its
				// idle frame buffers and textures separately from our bitmap caches.
				if !c.AllowIdleExit() {
					c.app.ReleaseCenterCaches()
					go debug.FreeOSMemory()
					return
				}
				c.app.DetachCenterWindow()
				win.Destroy()
				c.released = true
				if !c.tryIdleExit() {
					go debug.FreeOSMemory()
				}
			})
		})
	})
}

// A lost device is retried by MyGo once when possible. If hardware still
// cannot present, close only the control center, not the island or widgets.
func (c *centerWindow) hardwareFailure(err error) {
	log.Printf("control center hardware rendering: %v", err)
	c.gpuAlert = true
	if win := c.app.Win; win != nil {
		c.cancelRelease()
		c.app.EndCenterVisit()
		c.app.DetachCenterWindow()
		win.Destroy()
	}
	c.ready, c.released = false, true
	c.notifyVisibility(false)
	title, _ := windows.UTF16PtrFromString("点屿 · 控制中心")
	text, _ := windows.UTF16PtrFromString(fmt.Sprintf("D3D11 硬件渲染不可用，已关闭控制中心，未切换到 CPU 渲染。\n\n请检查显卡驱动，再重新打开控制中心。\n\n%v", err))
	const errorDialog = 0x00010010 // MB_SETFOREGROUND | MB_ICONERROR
	windows.NewLazySystemDLL("user32.dll").NewProc("MessageBoxW").Call(0, uintptr(unsafe.Pointer(text)), uintptr(unsafe.Pointer(title)), errorDialog)
	runtime.KeepAlive(text)
	runtime.KeepAlive(title)
	c.gpuAlert = false
	c.tryIdleExit()
}

func (c *centerWindow) tryIdleExit() bool {
	if c.AllowIdleExit() && c.released && !c.idleExit && c.app.CanIdleExit() {
		c.idleExit = true
		mygo.App.Quit()
	}
	return c.idleExit
}

// ackShown answers the requester's wake event only when the window is visible
// somewhere a user can actually see it. The old hidden instance parked its
// window at -21333,-21333; that must never be reported as a success.
func (c *centerWindow) ackShown() {
	win := c.app.Win
	if win == nil || !win.IsVisible() {
		return
	}
	r := win.Bounds()
	if r.X > -10000 && r.Y > -10000 && r.Width >= 200 && r.Height >= 200 {
		signalCenterShowAck(c.app.Data)
	}
}

func (c *centerWindow) cancelRelease() {
	c.hideGeneration++
	if c.release != nil {
		c.release.Stop()
		c.release = nil
	}
}
