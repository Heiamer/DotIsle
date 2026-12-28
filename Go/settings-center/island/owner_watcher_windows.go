//go:build windows

package island

import "golang.org/x/sys/windows"

type winOwnerProcessWaiter struct {
	handle windows.Handle
}

func (w *winOwnerProcessWaiter) Wait() (uint32, error, bool) {
	status, err := windows.WaitForSingleObject(w.handle, windows.INFINITE)
	var exitCode uint32
	codeErr := windows.GetExitCodeProcess(w.handle, &exitCode)
	return exitCode, codeErr, err == nil && status == windows.WAIT_OBJECT_0
}

func (w *winOwnerProcessWaiter) Close() {
	if w.handle != 0 {
		_ = windows.CloseHandle(w.handle)
		w.handle = 0
	}
}

func openWinOwnerProcess(pid uint32) (ownerProcessWaiter, error) {
	handle, err := windows.OpenProcess(windows.SYNCHRONIZE|windows.PROCESS_QUERY_LIMITED_INFORMATION, false, pid)
	if err != nil {
		handle, err = windows.OpenProcess(windows.SYNCHRONIZE, false, pid)
		if err != nil {
			return nil, err
		}
	}
	return &winOwnerProcessWaiter{handle: handle}, nil
}

// NewOwnerWatcher 创建基于 Win32 进程句柄的主进程生命周期监听器。
func NewOwnerWatcher(onManualStop func()) *OwnerWatcher {
	return NewOwnerWatcherWithOpener(openWinOwnerProcess, onManualStop)
}
