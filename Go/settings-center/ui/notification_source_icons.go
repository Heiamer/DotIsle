package ui

import (
	"encoding/base64"
	"strings"
	"time"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type notificationIconKey struct {
	source string
	pixels int
}

type notificationIconEntry struct {
	bitmap  *ui.Bitmap
	pending bool
	retry   time.Time
	used    time.Time
}

type notificationIconCache map[notificationIconKey]notificationIconEntry

func (a *App) clearNotificationIconCache() {
	a.notificationIcons = nil
}

func (a *App) notificationRowIcon(e goHistoryEvent, x, y, size float32, fallback uint32) {
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if bitmap := a.notificationSourceBitmap(e, size); bitmap != nil {
		alt := strings.TrimSpace(e.Title)
		if alt == "" {
			alt = "通知来源应用图标"
		} else {
			alt += " 图标"
		}
		ui.Image(bitmap).
			Fit(ui.Contain).Label(alt).Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(size), s.Height(size), s.Radius(size*.22)).IgnoreInput(true)
		return
	}
	Icon("volume_up", x, y, size, fallback)
}

func (a *App) notificationSourceBitmap(e goHistoryEvent, size float32) *ui.Bitmap {
	if e.Kind != "notice" || e.SourceID == "" || e.ID == "" || a.Win == nil || !a.Connected {
		return nil
	}
	physical := size * float32(displayDPI(a.Win.NativeHandle())) / 96
	pixels := 64
	if physical > 128 {
		pixels = 256
	} else if physical > 64 {
		pixels = 128
	}
	key := notificationIconKey{e.SourceID, pixels}
	if a.notificationIcons == nil {
		a.notificationIcons = make(notificationIconCache)
	}
	entry, found := a.notificationIcons[key]
	now := time.Now()
	if found {
		entry.used = now
		a.notificationIcons[key] = entry
		if entry.bitmap != nil || entry.pending || now.Before(entry.retry) {
			return entry.bitmap
		}
	}
	pending := 0
	var oldestKey notificationIconKey
	var oldest time.Time
	for candidate, cached := range a.notificationIcons {
		if cached.pending {
			pending++
		} else if oldest.IsZero() || cached.used.Before(oldest) {
			oldest, oldestKey = cached.used, candidate
		}
	}
	if pending >= 4 {
		return nil
	}
	if !found && len(a.notificationIcons) >= 64 {
		delete(a.notificationIcons, oldestKey)
	}
	a.notificationIcons[key] = notificationIconEntry{pending: true, used: now}
	a.startAsync(func() {
		bitmap, retryAfter := a.loadNotificationBitmap(e.ID, pixels)
		a.applyAsync(func() {
			if a.notificationIcons == nil {
				return
			}
			if a.Win == nil || !a.centerVisible {
				delete(a.notificationIcons, key)
				return
			}
			a.notificationIcons[key] = notificationIconEntry{bitmap: bitmap, used: time.Now(), retry: time.Now().Add(retryAfter)}
		})
	}, func(any) {
		if a.notificationIcons == nil {
			return
		}
		if a.Win == nil || !a.centerVisible {
			delete(a.notificationIcons, key)
			return
		}
		now := time.Now()
		a.notificationIcons[key] = notificationIconEntry{used: now, retry: now.Add(10 * time.Second)}
	})
	return nil
}

func (a *App) loadNotificationBitmap(id string, pixels int) (*ui.Bitmap, time.Duration) {
	args := map[string]any{"id": id, "pixels": pixels}
	deadline := time.Now().Add(2 * time.Second)
	for {
		reply, err := a.requestIsland60("notificationSourceIcon", args)
		if err != nil || reply["success"] != true {
			return nil, 10 * time.Second
		}
		if reply["pending"] != true {
			encoded, _ := reply["png"].(string)
			if len(encoded) == 0 || len(encoded) > 384*1024 {
				return nil, 5 * time.Minute
			}
			data, err := base64.StdEncoding.DecodeString(encoded)
			if err != nil {
				return nil, 5 * time.Minute
			}
			bitmap, _ := ui.DecodeBitmapScaled(data, pixels)
			return bitmap, 5 * time.Minute
		}
		if time.Now().After(deadline) {
			return nil, 2 * time.Second
		}
		time.Sleep(100 * time.Millisecond)
	}
}
