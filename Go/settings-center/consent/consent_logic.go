package consent

import (
	"errors"
	"strings"
)

// Copy holds localized strings for the first-launch disclaimer dialog.
type Copy struct {
	Locale            string
	WindowTitle       string
	ScrollHintPending string
	ScrollHintReady   string
	AcceptButton      string
	DeclineButton     string
	SaveErrorTitle    string
	SaveErrorBody     string
	DisclaimerText    string
}

// NormalizeLocale maps raw language tags to the supported disclaimer locales ("zh-CN" or "en-US").
func NormalizeLocale(lang string) string {
	norm := strings.ToLower(strings.ReplaceAll(strings.TrimSpace(lang), "_", "-"))
	if norm == "en" || strings.HasPrefix(norm, "en-") {
		return "en-US"
	}
	return "zh-CN"
}

// ResolveLocale picks the effective disclaimer locale: explicit settings Language takes priority,
// falling back to the OS UI locale and finally zh-CN.
func ResolveLocale(settingsLang, systemLang string) string {
	if strings.TrimSpace(settingsLang) != "" {
		return NormalizeLocale(settingsLang)
	}
	if strings.TrimSpace(systemLang) != "" {
		return NormalizeLocale(systemLang)
	}
	return "zh-CN"
}

// CopyForLocale returns the localized disclaimer text and dialog strings for the given locale.
func CopyForLocale(locale string) Copy {
	if NormalizeLocale(locale) == "en-US" {
		return Copy{
			Locale:            "en-US",
			WindowTitle:       "DotIsle · Terms of Use & Disclaimer",
			ScrollHintPending: "Please read the full disclaimer and scroll to the bottom to agree.",
			ScrollHintReady:   "Reached the bottom. Please decide whether to agree.",
			AcceptButton:      "Agree & Continue",
			DeclineButton:     "Decline & Exit",
			SaveErrorTitle:    "DotIsle · Unable to Save Consent",
			SaveErrorBody:     "Unable to save the local consent record, so the application will not start. Please check that the data directory is writable and try again.",
			DisclaimerText:    disclaimerEnUS,
		}
	}
	return Copy{
		Locale:            "zh-CN",
		WindowTitle:       "点屿 · 使用声明与免责条款",
		ScrollHintPending: "请阅读全文，滚动至文末后才能同意。",
		ScrollHintReady:   "已到文末，请决定是否同意。",
		AcceptButton:      "同意并继续",
		DeclineButton:     "不同意并退出",
		SaveErrorTitle:    "点屿 · 无法保存确认",
		SaveErrorBody:     "无法保存本机同意记录，软件不会启动。请检查数据目录是否可写后重试。",
		DisclaimerText:    disclaimerZhCN,
	}
}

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
