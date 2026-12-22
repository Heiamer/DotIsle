package main

import (
	"errors"
	"time"
)

// errMutexAlreadyExists marks a named mutex creation call that opened an
// existing kernel object (Windows ERROR_ALREADY_EXISTS) rather than creating
// a brand-new one.
var errMutexAlreadyExists = errors.New("single-instance mutex already exists")

type singleInstanceOps struct {
	createMutex  func() (uintptr, error)
	closeHandle  func(uintptr) error
	wakeAndAwait func() bool
	killStale    func()
	writePid     func()
	now          func() time.Time
	sleep        func(time.Duration)
	waitTimeout  time.Duration
	pollInterval time.Duration
}

func closeMutexHandle(closeFn func(uintptr) error, h uintptr) {
	if h != 0 && closeFn != nil {
		_ = closeFn(h)
	}
}

func acquireSingleInstanceWithOps(ops singleInstanceOps) bool {
	if ops.now == nil {
		ops.now = time.Now
	}
	if ops.sleep == nil {
		ops.sleep = time.Sleep
	}

	if h, err := ops.createMutex(); err == nil {
		// Keep the handle alive for the whole process; closing it would destroy
		// the only reference and let the next launch become a second resident.
		if ops.writePid != nil {
			ops.writePid()
		}
		return true
	} else if !errors.Is(err, errMutexAlreadyExists) {
		closeMutexHandle(ops.closeHandle, h)
		return true
	} else {
		closeMutexHandle(ops.closeHandle, h)
	}

	// A resident exists. Ask it to raise its window and wait until the window
	// reports itself visible; a warm process with no on-screen window cannot
	// satisfy this, which is exactly the state left behind by an earlier island.
	if ops.wakeAndAwait != nil && ops.wakeAndAwait() {
		return false
	}

	// Nobody answered: the holder is stale (hidden off-screen, idle-exiting, or
	// already dead). Remove it and try to become the resident ourselves.
	if ops.killStale != nil {
		ops.killStale()
	}

	deadline := ops.now().Add(ops.waitTimeout)
	for ops.now().Before(deadline) {
		ops.sleep(ops.pollInterval)
		if h, err := ops.createMutex(); err == nil {
			if ops.writePid != nil {
				ops.writePid()
			}
			return true
		} else if !errors.Is(err, errMutexAlreadyExists) {
			closeMutexHandle(ops.closeHandle, h)
			return true
		} else {
			// Close the duplicate handle opened against the existing mutex;
			// leaking it would keep the kernel object alive inside this process
			// and prevent takeover even after the stale owner exits.
			closeMutexHandle(ops.closeHandle, h)
		}
	}
	return false
}
