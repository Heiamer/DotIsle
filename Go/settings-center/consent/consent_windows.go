//go:build windows

// Package consent gates all normal startup before any data workers run.
package consent

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"time"
	"unsafe"

	"dotisle/settings/prefs"
	"golang.org/x/sys/windows"
)

const Revision = "2026-11-17.1"

func detectRuntimeLocale(data string) string {
	var configured string
	if b, err := os.ReadFile(filepath.Join(data, "settings.json")); err == nil {
		var cfg struct {
			Language string `json:"Language"`
		}
		if json.Unmarshal(prefs.StripUTF8BOM(b), &cfg) == nil {
			configured = cfg.Language
		}
	}
	var sysLang string
	if langID, _, _ := windows.NewLazySystemDLL("kernel32.dll").NewProc("GetUserDefaultUILanguage").Call(); langID != 0 {
		if (langID & 0x3ff) == 0x09 { // LANG_ENGLISH
			sysLang = "en-US"
		} else {
			sysLang = "zh-CN"
		}
	}
	return ResolveLocale(configured, sysLang)
}

func appVersion() string {
	path, err := os.Executable()
	if err == nil {
		for _, relative := range []string{"Assets/RuntimeFiles.json", "Portable.json"} {
			if b, err := os.ReadFile(filepath.Join(filepath.Dir(path), relative)); err == nil {
				var v struct {
					Version string `json:"version"`
				}
				if json.Unmarshal(prefs.StripUTF8BOM(b), &v) == nil && v.Version != "" {
					return v.Version
				}
			}
		}
	}
	return "6.0.3"
}

type record struct {
	AppVersion string `json:"appVersion"`
	Revision   string `json:"revision"`
	SHA256     string `json:"sha256"`
	Accepted   bool   `json:"accepted"`
	AcceptedAt int64  `json:"acceptedAtUnix"`
}

func digestFor(text string) string {
	sum := sha256.Sum256([]byte(strings.ReplaceAll(text, "\r\n", "\n")))
	return hex.EncodeToString(sum[:])
}
func digest() string {
	return digestFor(Text)
}
func accepted(data string) bool {
	b, err := os.ReadFile(filepath.Join(data, "consent.json"))
	if err != nil {
		return false
	}
	var r record
	// Consent is a one-time local decision; upgrades and document edits keep it.
	return json.Unmarshal(prefs.StripUTF8BOM(b), &r) == nil && r.Accepted && r.AcceptedAt > 0
}
func save(data string) error {
	return saveWithText(data, Text)
}
func saveWithText(data, text string) error {
	if err := os.MkdirAll(data, 0700); err != nil {
		return err
	}
	b, err := json.MarshalIndent(record{appVersion(), Revision, digestFor(text), true, time.Now().Unix()}, "", "  ")
	if err != nil {
		return err
	}
	f, err := os.CreateTemp(data, ".consent-*.tmp")
	if err != nil {
		return err
	}
	name := f.Name()
	defer os.Remove(name)
	if _, err = f.Write(b); err != nil {
		f.Close()
		return err
	}
	if err = f.Sync(); err != nil {
		f.Close()
		return err
	}
	if err = f.Close(); err != nil {
		return err
	}
	old, _ := windows.UTF16PtrFromString(name)
	dest, _ := windows.UTF16PtrFromString(filepath.Join(data, "consent.json"))
	return windows.MoveFileEx(old, dest, windows.MOVEFILE_REPLACE_EXISTING|windows.MOVEFILE_WRITE_THROUGH)
}
func message(text, title string, flags uintptr) uintptr {
	p, _ := windows.UTF16PtrFromString(text)
	t, _ := windows.UTF16PtrFromString(title)
	result, _, _ := windows.NewLazySystemDLL("user32.dll").NewProc("MessageBoxW").Call(0, uintptr(unsafe.Pointer(p)), uintptr(unsafe.Pointer(t)), flags)
	return result
}

func Ensure(data string) bool {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	// Serialize the center and island prompts for the same data directory.
	absolute, err := filepath.Abs(data)
	if err != nil {
		return false
	}
	sum := sha256.Sum256([]byte(strings.ToLower(strings.ReplaceAll(absolute, "/", "\\"))))
	name, err := windows.UTF16PtrFromString("Local.DotIsle.Consent." + hex.EncodeToString(sum[:]))
	if err != nil {
		return false
	}
	copy := CopyForLocale(detectRuntimeLocale(data))
	return ensureWithOps(consentOps{
		createMutex: func() (uintptr, error) {
			h, err := windows.CreateMutex(nil, false, name)
			if errors.Is(err, windows.ERROR_ALREADY_EXISTS) {
				return uintptr(h), errConsentMutexAlreadyExists
			}
			return uintptr(h), err
		},
		closeHandle: func(h uintptr) error {
			return windows.CloseHandle(windows.Handle(h))
		},
		waitForMutex: func(h uintptr) (consentWaitResult, error) {
			wait, err := windows.WaitForSingleObject(windows.Handle(h), windows.INFINITE)
			if err != nil {
				return consentWaitFailed, err
			}
			switch wait {
			case windows.WAIT_OBJECT_0:
				return consentWaitObject0, nil
			case windows.WAIT_ABANDONED:
				return consentWaitAbandoned, nil
			case uint32(windows.WAIT_TIMEOUT):
				return consentWaitTimeout, nil
			default:
				return consentWaitFailed, nil
			}
		},
		releaseMutex: func(h uintptr) error {
			return windows.ReleaseMutex(windows.Handle(h))
		},
		accepted: func() bool {
			return accepted(data)
		},
		prompt: func() bool {
			return documentDialogWithCopy(copy)
		},
		save: func() error {
			return saveWithText(data, copy.DisclaimerText)
		},
		showSaveError: func() {
			message(copy.SaveErrorBody, copy.SaveErrorTitle, 0x10010)
		},
	})
}
