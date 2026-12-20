//go:build windows

// Single-instance guard for the control center window: a named mutex keyed by the
// data directory. A second launch wakes the resident center and waits for proof
// that its window actually appeared. A hidden or dying resident that holds the
// mutex but never shows is replaced instead of leaving every later click
// unanswered.
package main

import (
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"
	"unsafe"

	"golang.org/x/sys/windows"
)

const (
	centerAckTimeout = 1500 * time.Millisecond
	centerMutexWait  = 2500 * time.Millisecond
	centerPollEvery  = 100 * time.Millisecond
)

func acquireSingleInstance(data string) bool {
	name := "Local.DotIsle.Center." + sanitizeMutexKey(data)
	p, err := windows.UTF16PtrFromString(name)
	if err != nil {
		return true // unusable name: run without the guard rather than not at all
	}
	if h, err := windows.CreateMutex(nil, false, p); err == nil {
		// Keep the handle alive for the whole process; closing it would destroy
		// the only reference and let the next launch become a second resident.
		writeCenterPid(data)
		return true
	} else if err != windows.ERROR_ALREADY_EXISTS {
		return true
	} else {
		windows.CloseHandle(h)
	}

	// A resident exists. Ask it to raise its window and wait until the window
	// reports itself visible; a warm process with no on-screen window cannot
	// satisfy this, which is exactly the state left behind by an earlier island.
	if wakeCenterAndAwait(data) {
		return false
	}
	// Nobody answered: the holder is stale (hidden off-screen, idle-exiting, or
	// already dead). Remove it and try to become the resident ourselves.
	killStaleCenter(data)
	deadline := time.Now().Add(centerMutexWait)
	for time.Now().Before(deadline) {
		time.Sleep(centerPollEvery)
		if _, err := windows.CreateMutex(nil, false, p); err == nil {
			writeCenterPid(data)
			return true
		} else if err != windows.ERROR_ALREADY_EXISTS {
			return true
		}
	}
	return false
}

func sanitizeMutexKey(data string) string {
	out := make([]rune, 0, len(data))
	for _, r := range data {
		switch {
		case r >= 'A' && r <= 'Z':
			out = append(out, r+'a'-'A')
		case (r >= 'a' && r <= 'z') || (r >= '0' && r <= '9'):
			out = append(out, r)
		default:
			out = append(out, '-')
		}
	}
	return string(out)
}

// centerShowEvent is signalled by a second launch so the running center raises its
// existing window instead of the process silently disappearing.
func centerShowEvent(data string) string {
	return "Local.DotIsle.Center.Show." + sanitizeMutexKey(data)
}

// centerAckEvent is signalled by the resident center only once its window is
// actually visible on screen. The requester waits on it before giving up.
func centerAckEvent(data string) string {
	return "Local.DotIsle.Center.Shown." + sanitizeMutexKey(data)
}

func signalCenterShow(data string) {
	p, err := windows.UTF16PtrFromString(centerShowEvent(data))
	if err != nil {
		return
	}
	h, err := windows.CreateEvent(nil, 0, 0, p)
	// ERROR_ALREADY_EXISTS is the normal case: the resident center created the
	// event first, and CreateEvent still returns a usable handle to it.
	if err != nil && err != windows.ERROR_ALREADY_EXISTS {
		return
	}
	defer windows.CloseHandle(h)
	_ = windows.SetEvent(h)
}

func signalCenterShowAck(data string) {
	p, err := windows.UTF16PtrFromString(centerAckEvent(data))
	if err != nil {
		return
	}
	h, err := windows.CreateEvent(nil, 0, 0, p)
	if err != nil && err != windows.ERROR_ALREADY_EXISTS {
		return
	}
	_ = windows.SetEvent(h)
	// With a waiter the object survives this close; without one the momentary
	// event is simply released again.
	windows.CloseHandle(h)
}

func wakeCenterAndAwait(data string) bool {
	p, err := windows.UTF16PtrFromString(centerAckEvent(data))
	if err != nil {
		return false
	}
	h, err := windows.CreateEvent(nil, 0, 0, p)
	if err != nil && err != windows.ERROR_ALREADY_EXISTS {
		return false
	}
	defer windows.CloseHandle(h)
	// Drop a stale acknowledgement from an earlier request before waking.
	_ = windows.ResetEvent(h)
	signalCenterShow(data)
	event, err := windows.WaitForSingleObject(h, uint32(centerAckTimeout/time.Millisecond))
	return err == nil && event == uint32(windows.WAIT_OBJECT_0)
}

// watchCenterShow raises the window whenever another launch targets this data dir.
func watchCenterShow(data string, show func()) {
	p, err := windows.UTF16PtrFromString(centerShowEvent(data))
	if err != nil {
		return
	}
	h, err := windows.CreateEvent(nil, 0, 0, p)
	if err != nil && err != windows.ERROR_ALREADY_EXISTS {
		return
	}
	go func() {
		defer windows.CloseHandle(h)
		for {
			event, err := windows.WaitForSingleObject(h, windows.INFINITE)
			if err != nil || event != uint32(windows.WAIT_OBJECT_0) {
				return
			}
			show()
		}
	}()
}

func centerPidPath(data string) string {
	return filepath.Join(data, "center.pid")
}

func centerPendingPagePath(data string) string {
	return filepath.Join(data, "center.page")
}

func writePendingPage(data, page string) {
	page = strings.TrimSpace(page)
	if data == "" || page == "" {
		return
	}
	_ = os.MkdirAll(data, 0o755)
	_ = os.WriteFile(centerPendingPagePath(data), []byte(page), 0o600)
}

func consumePendingPage(data string) string {
	if data == "" {
		return ""
	}
	p := centerPendingPagePath(data)
	raw, err := os.ReadFile(p)
	if err != nil {
		return ""
	}
	_ = os.Remove(p)
	return strings.TrimSpace(string(raw))
}

func writeCenterPid(data string) {
	_ = os.MkdirAll(data, 0o755)
	_ = os.WriteFile(centerPidPath(data), []byte(strconv.Itoa(os.Getpid())), 0o644)
}

func readCenterPid(data string) uint32 {
	b, err := os.ReadFile(centerPidPath(data))
	if err != nil {
		return 0
	}
	n, err := strconv.ParseUint(strings.TrimSpace(string(b)), 10, 32)
	if err != nil {
		return 0
	}
	return uint32(n)
}

type processEntry struct {
	pid, ppid uint32
	name      string
}

func processEntries() ([]processEntry, error) {
	snapshot, err := windows.CreateToolhelp32Snapshot(windows.TH32CS_SNAPPROCESS, 0)
	if err != nil {
		return nil, err
	}
	defer windows.CloseHandle(snapshot)
	var entry windows.ProcessEntry32
	entry.Size = uint32(unsafe.Sizeof(entry))
	var out []processEntry
	err = windows.Process32First(snapshot, &entry)
	for err == nil {
		out = append(out, processEntry{
			pid:  entry.ProcessID,
			ppid: entry.ParentProcessID,
			name: windows.UTF16ToString(entry.ExeFile[:]),
		})
		err = windows.Process32Next(snapshot, &entry)
	}
	return out, nil
}

func terminateProcess(pid uint32) {
	h, err := windows.OpenProcess(windows.PROCESS_TERMINATE, false, pid)
	if err != nil {
		return
	}
	defer windows.CloseHandle(h)
	_ = windows.TerminateProcess(h, 0)
}

// killStaleCenter removes the process that currently owns this data path's
// mutex but refused to show a window. The pid file written together with the
// mutex acquisition is authoritative; older versions did not write one, so fall
// back to removing centers whose parent island process is already gone.
func killStaleCenter(data string) {
	if pid := readCenterPid(data); pid != 0 && pid != uint32(os.Getpid()) {
		if name := processName(pid); strings.EqualFold(name, "LyricIsland.Center.exe") {
			terminateProcess(pid)
			return
		}
	}
	entries, err := processEntries()
	if err != nil {
		return
	}
	natives := make(map[uint32]bool)
	for _, e := range entries {
		if strings.EqualFold(e.name, "LyricIsland.exe") {
			natives[e.pid] = true
		}
	}
	for _, e := range entries {
		if !strings.EqualFold(e.name, "LyricIsland.Center.exe") || e.pid == uint32(os.Getpid()) {
			continue
		}
		// Keep a center owned by a live island instance (for example another
		// data directory's native). Orphaned centers are the stale ones.
		if e.ppid != 0 && natives[e.ppid] {
			continue
		}
		terminateProcess(e.pid)
	}
}

func processName(pid uint32) string {
	entries, err := processEntries()
	if err != nil {
		return ""
	}
	for _, e := range entries {
		if e.pid == pid {
			return e.name
		}
	}
	return ""
}
