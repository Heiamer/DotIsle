package main

import (
	"log"
	"runtime"
	"runtime/debug"
	"time"
	"unsafe"

	"dotisle/settings/i18n"
	"dotisle/settings/island"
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
	allowIdleExit      bool
	idleExit           bool
	released           bool
	gpuAlert           bool
}

func (c *centerWindow) ensureWindowBounds(win *mygo.Window) {
	if win == nil {
		return
	}
	current := win.Bounds()
	clamped, ok := clampWindowBounds(current, activeMonitorWorkAreasFn(), ui.WindowMinW, ui.WindowMinH)
	if !ok {
		return
	}
	if clamped != current {
		win.SetBounds(clamped)
	}
	c.position, c.hasPosition = clamped, true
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
		c.ensureWindowBounds(win)
		island.SetWindowVisible(true)
		win.Show()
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
	island.SetWindowVisible(true)
	monitors := activeMonitorWorkAreasFn()
	width, height := clampInitialWindowSize(ui.WindowW60, ui.WindowH60, monitors)
	options := mygo.WindowOptions{
		Title:             "点屿 · 控制中心",
		Width:             width,
		Height:            height,
		MinWidth:          ui.WindowMinW,
		MinHeight:         ui.WindowMinH,
		DisableFullScreen: true,
		Frameless:         true,
		Vibrancy:          mygo.VibrancyMica,
		BackgroundColor:   "transparent",
		Content:           content,
	}
	if c.hasPosition {
		if clamped, ok := clampWindowBounds(c.position, monitors, ui.WindowMinW, ui.WindowMinH); ok {
			c.position = clamped
			options.X, options.Y = clamped.X, clamped.Y
			options.Position = &mygo.Point{X: clamped.X, Y: clamped.Y}
			options.Width, options.Height = clamped.Width, clamped.Height
		} else {
			c.hasPosition = false
		}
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
		island.SetWindowVisible(true)
		c.ackShown()
	})
	win.OnHide(func() {
		if !win.IsMinimized() {
			if bounds := win.Bounds(); bounds.Width > 0 && bounds.Height > 0 {
				c.position, c.hasPosition = bounds, true
			}
		}
		c.app.EndCenterVisit()
		island.SetWindowVisible(false)
		c.cancelRelease()
		generation := c.hideGeneration
		c.release = time.AfterFunc(centerWindowGrace, func() {
			mygo.RunOnMain(func() {
				if c.hideGeneration != generation || c.app.Win != win || win.IsVisible() {
					return
				}
				c.release = nil
				c.app.DetachCenterWindow()
				win.Destroy()
				c.released = true
				island.SetWindowVisible(false)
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
	island.SetWindowVisible(false)
	if win := c.app.Win; win != nil {
		c.cancelRelease()
		c.app.EndCenterVisit()
		c.app.DetachCenterWindow()
		win.Destroy()
	}
	c.ready, c.released = false, true
	title, _ := windows.UTF16PtrFromString(i18n.T("err.center.gpu_dialog_title"))
	text, _ := windows.UTF16PtrFromString(i18n.T("err.center.gpu_dialog_body"))
	const errorDialog = 0x00010010 // MB_SETFOREGROUND | MB_ICONERROR
	windows.NewLazySystemDLL("user32.dll").NewProc("MessageBoxW").Call(0, uintptr(unsafe.Pointer(text)), uintptr(unsafe.Pointer(title)), errorDialog)
	runtime.KeepAlive(text)
	runtime.KeepAlive(title)
	c.gpuAlert = false
	c.tryIdleExit()
}

func (c *centerWindow) tryIdleExit() bool {
	if c.allowIdleExit && c.released && !c.idleExit && c.app.CanIdleExit() {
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
