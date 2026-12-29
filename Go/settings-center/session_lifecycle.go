package main

import (
	"os"
	"path/filepath"
	"sync"
)

// sessionShutdown coordinates idempotent, thread-safe cleanup when Windows
// signals WM_ENDSESSION (logoff / reboot) or when the resident center exits.
type sessionShutdown struct {
	mu               sync.Mutex
	ended            bool
	dataDir          string
	closeAPI         func()
	stopHost         func()
	cancelBackground func()
	runOnMain        func(func())
	stopMail         func()
	quitApp          func()
}

// removeLocalAPIEndpoint deletes a stale api-endpoint.json in dataDir if it
// still exists as a regular file or symlink. It is safe and idempotent.
func removeLocalAPIEndpoint(dataDir string) error {
	if dataDir == "" {
		return nil
	}
	target := filepath.Join(dataDir, "api-endpoint.json")
	info, err := os.Lstat(target)
	if err != nil {
		if os.IsNotExist(err) {
			return nil
		}
		return err
	}
	if info.IsDir() {
		return nil
	}
	if err := os.Remove(target); err != nil && !os.IsNotExist(err) {
		return err
	}
	return nil
}

// HandleQueryEndSession always permits Windows logoff/reboot without blocking.
func (s *sessionShutdown) HandleQueryEndSession() bool {
	return true
}

// HandleEndSession executes synchronous cleanup (localapi server shutdown &
// endpoint removal, desktop widget host stop, mail worker stop) at most once
// when ending is true. When ending is false (session end cancelled by another
// application), it leaves the resident center untouched and returns false.
func (s *sessionShutdown) HandleEndSession(ending bool) bool {
	if !ending {
		return false
	}
	s.mu.Lock()
	if s.ended {
		s.mu.Unlock()
		return false
	}
	s.ended = true
	closeAPI := s.closeAPI
	stopHost := s.stopHost
	cancelBackground := s.cancelBackground
	runOnMain := s.runOnMain
	stopMail := s.stopMail
	quitApp := s.quitApp
	dataDir := s.dataDir
	s.mu.Unlock()

	if closeAPI != nil {
		closeAPI()
	}
	_ = removeLocalAPIEndpoint(dataDir)
	if stopHost != nil {
		stopHost()
	}
	if cancelBackground != nil {
		cancelBackground()
	}
	uiCleanup := func() {
		if stopMail != nil {
			stopMail()
		}
		if quitApp != nil {
			quitApp()
		}
	}
	if runOnMain != nil {
		runOnMain(uiCleanup)
	} else {
		uiCleanup()
	}
	return true
}

// HasEnded reports whether HandleEndSession has already executed.
func (s *sessionShutdown) HasEnded() bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.ended
}

// localAPIService abstracts localapi.Server for lifecycle coordination and tests.
type localAPIService interface {
	Publish(snapshot map[string]any)
	Close()
}

// localAPILifecycle serializes lazy startup and shutdown of the local API server
// so that once Close() is invoked (e.g., on WM_ENDSESSION or owner exit), concurrent
// or subsequent Publish() calls never recreate api-endpoint.json or leak a server.
type localAPILifecycle struct {
	mu        sync.Mutex
	service   localAPIService
	closed    bool
	startFn   func() (localAPIService, error)
	onStarted func()
}

// localAPIRawPublisher is an optional fast path implemented by *localapi.Server
// to publish already-serialized JSON bytes without cloning or re-marshaling.
type localAPIRawPublisher interface {
	PublishRaw(raw []byte)
}

func (l *localAPILifecycle) ensureStarted(onStarted func()) (localAPIService, bool, error) {
	l.mu.Lock()
	if l.closed {
		l.mu.Unlock()
		return nil, false, nil
	}
	service := l.service
	startFn := l.startFn
	defaultOnStarted := l.onStarted
	l.mu.Unlock()

	if service == nil {
		if startFn == nil {
			return nil, false, nil
		}
		started, err := startFn()
		if err != nil {
			return nil, false, err
		}
		l.mu.Lock()
		if l.closed {
			l.mu.Unlock()
			started.Close()
			return nil, false, nil
		}
		if l.service == nil {
			l.service = started
			service = started
		} else {
			service = l.service
		}
		l.mu.Unlock()
		if service != started {
			started.Close()
		} else {
			if defaultOnStarted != nil {
				defaultOnStarted()
			}
			if onStarted != nil {
				onStarted()
			}
		}
	}
	return service, true, nil
}

func (l *localAPILifecycle) EnsureStarted(onStarted func()) (bool, error) {
	_, ok, err := l.ensureStarted(onStarted)
	return ok, err
}

func (l *localAPILifecycle) Publish(snapshot map[string]any, onStarted func()) (bool, error) {
	service, ok, err := l.ensureStarted(onStarted)
	if !ok || err != nil {
		return ok, err
	}
	service.Publish(snapshot)
	return true, nil
}

func (l *localAPILifecycle) PublishRaw(raw []byte, fallback map[string]any, onStarted func()) (bool, error) {
	service, ok, err := l.ensureStarted(onStarted)
	if !ok || err != nil {
		return ok, err
	}
	if len(raw) > 0 {
		if fast, hasRaw := service.(localAPIRawPublisher); hasRaw {
			fast.PublishRaw(raw)
			return true, nil
		}
	}
	service.Publish(cloneSnapshot(fallback))
	return true, nil
}

func (l *localAPILifecycle) Close() {
	l.mu.Lock()
	l.closed = true
	service := l.service
	l.service = nil
	l.mu.Unlock()
	if service != nil {
		service.Close()
	}
}
