package consent

import (
	"errors"
	"slices"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
)

func TestEnsureAlreadyExistsWaitsAndSeesSavedConsentWithoutPrompting(t *testing.T) {
	var events []string
	promptCalled := false
	saveCalled := false

	ok := ensureWithOps(consentOps{
		createMutex: func() (uintptr, error) {
			events = append(events, "create:already_exists")
			return 42, errConsentMutexAlreadyExists
		},
		waitForMutex: func(h uintptr) (consentWaitResult, error) {
			if h != 42 {
				t.Fatalf("unexpected handle %d", h)
			}
			events = append(events, "wait:object_0")
			return consentWaitObject0, nil
		},
		releaseMutex: func(h uintptr) error {
			if h != 42 {
				t.Fatalf("unexpected release handle %d", h)
			}
			events = append(events, "release")
			return nil
		},
		closeHandle: func(h uintptr) error {
			if h != 42 {
				t.Fatalf("unexpected close handle %d", h)
			}
			events = append(events, "close")
			return nil
		},
		accepted: func() bool {
			events = append(events, "accepted:true")
			return true
		},
		prompt: func() bool {
			promptCalled = true
			return false
		},
		save: func() error {
			saveCalled = true
			return nil
		},
	})
	if !ok {
		t.Fatal("expected Ensure to return true when peer already saved consent")
	}
	if promptCalled || saveCalled {
		t.Fatalf("expected no prompt/save after peer accepted, got prompt=%v save=%v", promptCalled, saveCalled)
	}
	want := []string{"create:already_exists", "wait:object_0", "accepted:true", "release", "close"}
	if !slices.Equal(events, want) {
		t.Fatalf("unexpected lifecycle order:\n got: %v\nwant: %v", events, want)
	}
}

func TestEnsureAlreadyExistsWaitAbandonedPromptsSavesAndReleases(t *testing.T) {
	var events []string

	ok := ensureWithOps(consentOps{
		createMutex: func() (uintptr, error) {
			events = append(events, "create:already_exists")
			return 99, errConsentMutexAlreadyExists
		},
		waitForMutex: func(h uintptr) (consentWaitResult, error) {
			events = append(events, "wait:abandoned")
			return consentWaitAbandoned, nil
		},
		releaseMutex: func(h uintptr) error {
			events = append(events, "release")
			return nil
		},
		closeHandle: func(h uintptr) error {
			events = append(events, "close")
			return nil
		},
		accepted: func() bool {
			events = append(events, "accepted:false")
			return false
		},
		prompt: func() bool {
			events = append(events, "prompt:ok")
			return true
		},
		save: func() error {
			events = append(events, "save:ok")
			return nil
		},
	})
	if !ok {
		t.Fatal("expected Ensure to recover from WAIT_ABANDONED and succeed")
	}
	want := []string{
		"create:already_exists",
		"wait:abandoned",
		"accepted:false",
		"prompt:ok",
		"save:ok",
		"release",
		"close",
	}
	if !slices.Equal(events, want) {
		t.Fatalf("unexpected lifecycle order:\n got: %v\nwant: %v", events, want)
	}
}

func TestEnsurePromptDeclinedAndSaveErrorReleaseAndCloseCleanly(t *testing.T) {
	t.Run("prompt declined", func(t *testing.T) {
		var events []string
		ok := ensureWithOps(consentOps{
			createMutex:  func() (uintptr, error) { return 11, errConsentMutexAlreadyExists },
			waitForMutex: func(uintptr) (consentWaitResult, error) { return consentWaitObject0, nil },
			releaseMutex: func(uintptr) error { events = append(events, "release"); return nil },
			closeHandle:  func(uintptr) error { events = append(events, "close"); return nil },
			accepted:     func() bool { return false },
			prompt:       func() bool { return false },
			save:         func() error { t.Fatal("save should not run when prompt declined"); return nil },
		})
		if ok {
			t.Fatal("expected false when user declines consent")
		}
		if !slices.Equal(events, []string{"release", "close"}) {
			t.Fatalf("expected [release close], got %v", events)
		}
	})

	t.Run("save failure", func(t *testing.T) {
		var events []string
		errShown := false
		ok := ensureWithOps(consentOps{
			createMutex:   func() (uintptr, error) { return 12, nil },
			waitForMutex:  func(uintptr) (consentWaitResult, error) { return consentWaitObject0, nil },
			releaseMutex:  func(uintptr) error { events = append(events, "release"); return nil },
			closeHandle:   func(uintptr) error { events = append(events, "close"); return nil },
			accepted:      func() bool { return false },
			prompt:        func() bool { return true },
			save:          func() error { return errors.New("disk full") },
			showSaveError: func() { errShown = true },
		})
		if ok {
			t.Fatal("expected false on save error")
		}
		if !errShown {
			t.Fatal("expected showSaveError to be called")
		}
		if !slices.Equal(events, []string{"release", "close"}) {
			t.Fatalf("expected [release close], got %v", events)
		}
	})
}

func TestEnsureCreateAndWaitErrorsDoNotLeakHandles(t *testing.T) {
	t.Run("real create error with zero handle", func(t *testing.T) {
		closeCalled := false
		waitCalled := false
		ok := ensureWithOps(consentOps{
			createMutex:  func() (uintptr, error) { return 0, errors.New("access denied") },
			closeHandle:  func(uintptr) error { closeCalled = true; return nil },
			waitForMutex: func(uintptr) (consentWaitResult, error) { waitCalled = true; return consentWaitObject0, nil },
		})
		if ok {
			t.Fatal("expected false on CreateMutex failure")
		}
		if closeCalled || waitCalled {
			t.Fatalf("expected no close/wait for zero handle, got close=%v wait=%v", closeCalled, waitCalled)
		}
	})

	t.Run("real create error with non-zero handle closes handle", func(t *testing.T) {
		var closed []uintptr
		ok := ensureWithOps(consentOps{
			createMutex: func() (uintptr, error) { return 55, errors.New("unexpected os error") },
			closeHandle: func(h uintptr) error { closed = append(closed, h); return nil },
		})
		if ok {
			t.Fatal("expected false on CreateMutex failure")
		}
		if !slices.Equal(closed, []uintptr{55}) {
			t.Fatalf("expected handle 55 closed, got %v", closed)
		}
	})

	t.Run("already exists with zero handle returns false safely", func(t *testing.T) {
		waitCalled := false
		ok := ensureWithOps(consentOps{
			createMutex:  func() (uintptr, error) { return 0, errConsentMutexAlreadyExists },
			closeHandle:  func(uintptr) error { t.Fatal("must not close zero handle"); return nil },
			waitForMutex: func(uintptr) (consentWaitResult, error) { waitCalled = true; return consentWaitObject0, nil },
		})
		if ok || waitCalled {
			t.Fatalf("expected safe false without wait, got ok=%v waitCalled=%v", ok, waitCalled)
		}
	})

	for _, tc := range []struct {
		name   string
		result consentWaitResult
		err    error
	}{
		{name: "wait timeout", result: consentWaitTimeout, err: nil},
		{name: "wait failed", result: consentWaitFailed, err: nil},
		{name: "wait error", result: consentWaitObject0, err: errors.New("invalid handle")},
	} {
		t.Run(tc.name, func(t *testing.T) {
			var closed []uintptr
			releaseCalled := false
			ok := ensureWithOps(consentOps{
				createMutex:  func() (uintptr, error) { return 88, errConsentMutexAlreadyExists },
				waitForMutex: func(uintptr) (consentWaitResult, error) { return tc.result, tc.err },
				releaseMutex: func(uintptr) error { releaseCalled = true; return nil },
				closeHandle:  func(h uintptr) error { closed = append(closed, h); return nil },
				accepted:     func() bool { t.Fatal("accepted must not run after wait failure"); return false },
			})
			if ok {
				t.Fatal("expected false on wait failure")
			}
			if releaseCalled {
				t.Fatal("must not call ReleaseMutex when wait did not acquire ownership")
			}
			if !slices.Equal(closed, []uintptr{88}) {
				t.Fatalf("expected handle 88 closed, got %v", closed)
			}
		})
	}
}

func TestEnsureConcurrentStartupSerializesWithoutLeaks(t *testing.T) {
	var (
		handleMu    sync.Mutex
		nextHandle  uintptr = 1000
		openHandles         = make(map[uintptr]struct{})
		mutexCh             = make(chan struct{}, 1)
		isAccepted  atomic.Bool
		promptCount atomic.Int32
	)
	mutexCh <- struct{}{}

	makeOps := func() consentOps {
		return consentOps{
			createMutex: func() (uintptr, error) {
				handleMu.Lock()
				defer handleMu.Unlock()
				existed := len(openHandles) > 0
				nextHandle++
				h := nextHandle
				openHandles[h] = struct{}{}
				if existed {
					return h, errConsentMutexAlreadyExists
				}
				return h, nil
			},
			closeHandle: func(h uintptr) error {
				handleMu.Lock()
				defer handleMu.Unlock()
				delete(openHandles, h)
				return nil
			},
			waitForMutex: func(uintptr) (consentWaitResult, error) {
				<-mutexCh
				return consentWaitObject0, nil
			},
			releaseMutex: func(uintptr) error {
				mutexCh <- struct{}{}
				return nil
			},
			accepted: func() bool {
				return isAccepted.Load()
			},
			prompt: func() bool {
				promptCount.Add(1)
				return true
			},
			save: func() error {
				isAccepted.Store(true)
				return nil
			},
		}
	}

	const workers = 8
	var wg sync.WaitGroup
	results := make([]bool, workers)
	for i := range workers {
		wg.Add(1)
		go func(idx int) {
			defer wg.Done()
			results[idx] = ensureWithOps(makeOps())
		}(i)
	}
	wg.Wait()

	for i, ok := range results {
		if !ok {
			t.Fatalf("worker %d returned false", i)
		}
	}
	if got := promptCount.Load(); got != 1 {
		t.Fatalf("expected prompt exactly once across concurrent launches, got %d", got)
	}
	handleMu.Lock()
	remaining := len(openHandles)
	handleMu.Unlock()
	if remaining != 0 {
		t.Fatalf("expected 0 open handles after all workers finished, got %d", remaining)
	}
}

func TestConsentI18nLocaleResolutionAndCopy(t *testing.T) {
	if got := NormalizeLocale("en_GB"); got != "en-US" {
		t.Fatalf("NormalizeLocale(en_GB) = %q, want en-US", got)
	}
	if got := NormalizeLocale("en"); got != "en-US" {
		t.Fatalf("NormalizeLocale(en) = %q, want en-US", got)
	}
	if got := NormalizeLocale("zh_CN"); got != "zh-CN" {
		t.Fatalf("NormalizeLocale(zh_CN) = %q, want zh-CN", got)
	}
	if got := NormalizeLocale(""); got != "zh-CN" {
		t.Fatalf("NormalizeLocale(\"\") = %q, want zh-CN", got)
	}

	if got := ResolveLocale("en-US", "zh-CN"); got != "en-US" {
		t.Fatalf("expected settings locale to override system locale, got %q", got)
	}
	if got := ResolveLocale("", "en-GB"); got != "en-US" {
		t.Fatalf("expected system locale fallback, got %q", got)
	}
	if got := ResolveLocale("", ""); got != "zh-CN" {
		t.Fatalf("expected default zh-CN fallback, got %q", got)
	}

	zh := CopyForLocale("zh-CN")
	en := CopyForLocale("en-US")
	if zh.Locale != "zh-CN" || en.Locale != "en-US" {
		t.Fatalf("unexpected locales: zh=%q en=%q", zh.Locale, en.Locale)
	}
	if !strings.Contains(zh.DisclaimerText, "一、软件性质与用途") || !strings.Contains(zh.DisclaimerText, "七、阅读、同意与退出") {
		t.Fatal("zh-CN disclaimer missing expected sections")
	}
	if !strings.Contains(en.DisclaimerText, "1. Nature and Purpose of the Software") || !strings.Contains(en.DisclaimerText, "7. Reading, Consent, and Exit") {
		t.Fatal("en-US disclaimer missing expected sections")
	}
	if zh.AcceptButton == en.AcceptButton || zh.DeclineButton == en.DeclineButton || zh.WindowTitle == en.WindowTitle {
		t.Fatal("expected distinct localized UI copy between zh-CN and en-US")
	}
	if Text != zh.DisclaimerText {
		t.Fatal("default Text should remain aligned with zh-CN disclaimer")
	}
}
