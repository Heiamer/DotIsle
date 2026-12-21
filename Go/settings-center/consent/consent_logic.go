package consent

import "errors"

type consentWaitResult int

const (
	consentWaitObject0 consentWaitResult = iota
	consentWaitAbandoned
	consentWaitTimeout
	consentWaitFailed
)

// errConsentMutexAlreadyExists marks a named mutex creation call that opened
// an existing kernel object (Windows ERROR_ALREADY_EXISTS).
var errConsentMutexAlreadyExists = errors.New("consent mutex already exists")

type consentOps struct {
	createMutex   func() (uintptr, error)
	closeHandle   func(uintptr) error
	waitForMutex  func(uintptr) (consentWaitResult, error)
	releaseMutex  func(uintptr) error
	accepted      func() bool
	prompt        func() bool
	save          func() error
	showSaveError func()
}

func closeConsentHandle(closeFn func(uintptr) error, h uintptr) {
	if h != 0 && closeFn != nil {
		_ = closeFn(h)
	}
}

func ensureWithOps(ops consentOps) bool {
	lock, err := ops.createMutex()
	if err != nil && !errors.Is(err, errConsentMutexAlreadyExists) {
		closeConsentHandle(ops.closeHandle, lock)
		return false
	}
	if lock == 0 {
		return false
	}
	defer closeConsentHandle(ops.closeHandle, lock)

	wait, err := ops.waitForMutex(lock)
	if err != nil || (wait != consentWaitObject0 && wait != consentWaitAbandoned) {
		return false
	}
	defer func() {
		if ops.releaseMutex != nil {
			_ = ops.releaseMutex(lock)
		}
	}()

	if ops.accepted() {
		return true
	}
	if !ops.prompt() {
		return false
	}
	if err := ops.save(); err != nil {
		if ops.showSaveError != nil {
			ops.showSaveError()
		}
		return false
	}
	return true
}
