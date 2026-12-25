//go:build windows

package main

import (
	"runtime"
	"sync"
	"syscall"
	"unsafe"

	"golang.org/x/sys/windows"
)

const (
	wmDestroy         = 0x0002
	wmClose           = 0x0010
	wmQueryEndSession = 0x0011
	wmEndSession      = 0x0016

	wsPopup        = 0x80000000
	wsExToolWindow = 0x00000080
	wsExNoActivate = 0x08000000
)

var (
	sessionUser32           = windows.NewLazySystemDLL("user32.dll")
	sessionKernel32         = windows.NewLazySystemDLL("kernel32.dll")
	procGetModuleHandleW    = sessionKernel32.NewProc("GetModuleHandleW")
	procRegisterClassExW    = sessionUser32.NewProc("RegisterClassExW")
	procUnregisterClassW    = sessionUser32.NewProc("UnregisterClassW")
	procCreateWindowExW     = sessionUser32.NewProc("CreateWindowExW")
	procDestroyWindow       = sessionUser32.NewProc("DestroyWindow")
	procDefWindowProcW      = sessionUser32.NewProc("DefWindowProcW")
	procGetMessageW         = sessionUser32.NewProc("GetMessageW")
	procTranslateMessage    = sessionUser32.NewProc("TranslateMessage")
	procDispatchMessageW    = sessionUser32.NewProc("DispatchMessageW")
	procPostMessageW        = sessionUser32.NewProc("PostMessageW")
	procPostQuitMessage     = sessionUser32.NewProc("PostQuitMessage")
	sessionWatcherMu        sync.Mutex
	sessionWatcherCallbacks = map[uintptr]*sessionShutdown{}
	sessionWatcherProcOnce  sync.Once
	sessionWatcherProcPtr   uintptr
)

type wndClassExW struct {
	cbSize        uint32
	style         uint32
	lpfnWndProc   uintptr
	cbClsExtra    int32
	cbWndExtra    int32
	hInstance     uintptr
	hIcon         uintptr
	hCursor       uintptr
	hbrBackground uintptr
	lpszMenuName  *uint16
	lpszClassName *uint16
	hIconSm       uintptr
}

type winMsg struct {
	hwnd    uintptr
	message uint32
	wParam  uintptr
	lParam  uintptr
	time    uint32
	pt      struct{ x, y int32 }
}

func sessionWatcherWndProc(hwnd uintptr, msg uint32, wParam, lParam uintptr) uintptr {
	switch msg {
	case wmQueryEndSession:
		sessionWatcherMu.Lock()
		handler := sessionWatcherCallbacks[hwnd]
		sessionWatcherMu.Unlock()
		if handler == nil || handler.HandleQueryEndSession() {
			return 1
		}
		return 0
	case wmEndSession:
		if wParam != 0 {
			sessionWatcherMu.Lock()
			handler := sessionWatcherCallbacks[hwnd]
			sessionWatcherMu.Unlock()
			if handler != nil {
				handler.HandleEndSession(true)
			}
			procPostQuitMessage.Call(0)
		}
		return 0
	case wmClose:
		procDestroyWindow.Call(hwnd)
		return 0
	case wmDestroy:
		sessionWatcherMu.Lock()
		delete(sessionWatcherCallbacks, hwnd)
		sessionWatcherMu.Unlock()
		procPostQuitMessage.Call(0)
		return 0
	}
	ret, _, _ := procDefWindowProcW.Call(hwnd, uintptr(msg), wParam, lParam)
	return ret
}

// startSessionWatcher creates a hidden top-level Win32 window (not HWND_MESSAGE,
// which does not receive WM_QUERYENDSESSION/WM_ENDSESSION broadcasts) on a
// dedicated OS thread so the resident control center always flushes and removes
// its localapi endpoint file on Windows logoff/reboot even when its MyGo window
// is hidden or released.
func startSessionWatcher(handler *sessionShutdown) func() {
	if handler == nil {
		return func() {}
	}
	sessionWatcherProcOnce.Do(func() {
		sessionWatcherProcPtr = syscall.NewCallback(sessionWatcherWndProc)
	})

	ready := make(chan uintptr, 1)
	done := make(chan struct{})

	go func() {
		defer close(done)
		runtime.LockOSThread()
		defer runtime.UnlockOSThread()

		hInst, _, _ := procGetModuleHandleW.Call(0)
		className, err := windows.UTF16PtrFromString("DotIsle.Center.SessionWatcher")
		if err != nil {
			ready <- 0
			return
		}
		wc := wndClassExW{
			cbSize:        uint32(unsafe.Sizeof(wndClassExW{})),
			lpfnWndProc:   sessionWatcherProcPtr,
			hInstance:     hInst,
			lpszClassName: className,
		}
		procRegisterClassExW.Call(uintptr(unsafe.Pointer(&wc)))

		title, _ := windows.UTF16PtrFromString("DotIsle Session Watcher")
		hwnd, _, _ := procCreateWindowExW.Call(
			wsExToolWindow|wsExNoActivate,
			uintptr(unsafe.Pointer(className)),
			uintptr(unsafe.Pointer(title)),
			wsPopup,
			0, 0, 0, 0,
			0, 0, hInst, 0,
		)
		runtime.KeepAlive(title)
		if hwnd == 0 {
			ready <- 0
			return
		}

		sessionWatcherMu.Lock()
		sessionWatcherCallbacks[hwnd] = handler
		sessionWatcherMu.Unlock()
		ready <- hwnd

		var m winMsg
		for {
			ret, _, _ := procGetMessageW.Call(uintptr(unsafe.Pointer(&m)), 0, 0, 0)
			if int32(ret) <= 0 {
				break
			}
			procTranslateMessage.Call(uintptr(unsafe.Pointer(&m)))
			procDispatchMessageW.Call(uintptr(unsafe.Pointer(&m)))
		}

		sessionWatcherMu.Lock()
		delete(sessionWatcherCallbacks, hwnd)
		sessionWatcherMu.Unlock()
		procDestroyWindow.Call(hwnd)
		procUnregisterClassW.Call(uintptr(unsafe.Pointer(className)), hInst)
		runtime.KeepAlive(className)
	}()

	hwnd := <-ready
	var stopOnce sync.Once
	return func() {
		stopOnce.Do(func() {
			if hwnd != 0 {
				procPostMessageW.Call(hwnd, wmClose, 0, 0)
			}
			<-done
		})
	}
}
