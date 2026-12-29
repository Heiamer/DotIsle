// DotIsle 2.0 × COUI 17 日历同步工作台（一站式平台与本地 .ics 导入 + 灵动岛日程倒计时 + 一键安全入会）。
package ui

import (
	"crypto/rand"
	"dotisle/settings/i18n"
	"encoding/hex"
	"errors"
	"fmt"
	"math"
	"net"
	"net/url"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"time"

	"dotisle/settings/island"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type discoveredIcsFile struct {
	Name    string
	Path    string
	ModTime time.Time
}

type calendarFormState struct {
	open       bool
	busy       bool
	kindIdx    int // 0=ics, 1=caldav
	name       string
	rawURL     string
	username   string
	secret     string
	guideURL   string
	guideHint  string
	errMsg     string
	scanned    bool
	localFiles []discoveredIcsFile
}

func (f *calendarFormState) reset() {
	f.open = false
	f.busy = false
	f.kindIdx = 0
	f.name = ""
	f.rawURL = ""
	f.username = ""
	f.secret = ""
	f.guideURL = ""
	f.guideHint = ""
	f.errMsg = ""
}

func validCalendarSourceID(id string) bool {
	if len(id) == 0 || len(id) > 64 {
		return false
	}
	for i := 0; i < len(id); i++ {
		c := id[i]
		ok := (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'
		if !ok {
			return false
		}
	}
	return true
}

func newCalendarSourceID() (string, error) {
	var buf [8]byte
	if _, err := rand.Read(buf[:]); err != nil {
		return "", errors.New(tr(i18n.KeyUiCalendarSync9ea4719f))
	}
	return "cal-" + hex.EncodeToString(buf[:]), nil
}

// normalizeCalendarURL 自动去除首尾空白与引号，并将 Apple/飞书/Outlook 常见的 webcal:// 自动规范化为 https://。
func normalizeCalendarURL(raw string) string {
	s := strings.TrimSpace(raw)
	if len(s) >= 2 && ((s[0] == '"' && s[len(s)-1] == '"') || (s[0] == '\'' && s[len(s)-1] == '\'')) {
		s = strings.TrimSpace(s[1 : len(s)-1])
	}
	low := strings.ToLower(s)
	if strings.HasPrefix(low, "webcals://") {
		return "https://" + s[10:]
	}
	if strings.HasPrefix(low, "webcal://") {
		return "https://" + s[9:]
	}
	return s
}

// isPublicCalendarIP 严格校验 IP 是否为公网单播地址（拦截环回/私网/链路本地/文档段/6to4 内嵌私网）。
func isPublicCalendarIP(ip net.IP) bool {
	if ip == nil {
		return false
	}
	if ip.IsLoopback() || ip.IsPrivate() || ip.IsLinkLocalUnicast() || ip.IsLinkLocalMulticast() ||
		ip.IsMulticast() || ip.IsUnspecified() || ip.IsInterfaceLocalMulticast() {
		return false
	}
	if v4 := ip.To4(); v4 != nil {
		if v4[0] == 0 || v4[0] >= 224 {
			return false
		}
		if v4[0] == 100 && v4[1] >= 64 && v4[1] <= 127 {
			return false
		}
		if v4[0] == 192 && v4[1] == 0 && (v4[2] == 0 || v4[2] == 2) {
			return false
		}
		if v4[0] == 198 && (v4[1] == 18 || v4[1] == 19) {
			return false
		}
		if v4[0] == 198 && v4[1] == 51 && v4[2] == 100 {
			return false
		}
		if v4[0] == 203 && v4[1] == 0 && v4[2] == 113 {
			return false
		}
		return true
	}
	ip16 := ip.To16()
	if ip16 == nil {
		return false
	}
	if ip16[0] == 0x20 && ip16[1] == 0x01 && ip16[2] == 0x0d && ip16[3] == 0xb8 {
		return false
	}
	if ip16[0] == 0x20 && ip16[1] == 0x02 {
		embeddedV4 := net.IPv4(ip16[2], ip16[3], ip16[4], ip16[5])
		return isPublicCalendarIP(embeddedV4)
	}
	return true
}

// validateCalendarSourceURL 强制仅允许公网 HTTPS（含自动转换的 webcal://），拒绝凭据嵌入与私网地址。
func validateCalendarSourceURL(raw string) error {
	s := normalizeCalendarURL(raw)
	if s == "" || len(s) > 2048 {
		return errors.New(tr(i18n.KeyUiCalendarSync5e9214a1))
	}
	for i := 0; i < len(s); i++ {
		if s[i] <= 0x20 || s[i] == 0x7f {
			return errors.New(tr(i18n.KeyUiCalendarSyncD5868af2))
		}
	}
	u, err := url.Parse(s)
	if err != nil || !strings.EqualFold(u.Scheme, "https") {
		return errors.New(tr(i18n.KeyUiCalendarSync2a83dc1b))
	}
	if u.User != nil {
		return errors.New(tr(i18n.KeyUiCalendarSync62493b77))
	}
	host := strings.ToLower(strings.TrimSuffix(u.Hostname(), "."))
	if host == "" {
		return errors.New(tr(i18n.KeyUiCalendarSync3a12370a))
	}
	if host == "localhost" || host == "ip6-localhost" || host == "ip6-loopback" ||
		strings.HasSuffix(host, ".localhost") || strings.HasSuffix(host, ".local") ||
		strings.HasSuffix(host, ".internal") || strings.HasSuffix(host, ".home.arpa") ||
		strings.HasSuffix(host, ".localdomain") {
		return errors.New(tr(i18n.KeyUiCalendarSync587031d8))
	}
	if ip := net.ParseIP(host); ip != nil && !isPublicCalendarIP(ip) {
		return errors.New(tr(i18n.KeyUiCalendarSyncC3fb04f7))
	}
	return nil
}

// maskCalendarURL 按 Unicode 字符安全脱敏 URL 或展示本地文件名。
func maskCalendarURL(raw, kind string) string {
	if strings.EqualFold(kind, "file") {
		base := filepath.Base(raw)
		if base == "" || base == "." {
			return tr(i18n.KeyUiCalendarSyncD86893d7)
		}
		return tr(i18n.KeyUiCalendarSync6ed7769a) + base
	}
	u, err := url.Parse(normalizeCalendarURL(raw))
	if err != nil || u.Host == "" {
		return "https://…"
	}
	pathRunes := []rune(u.Path)
	if len(pathRunes) <= 1 {
		return "https://" + u.Host
	}
	if len(pathRunes) > 10 {
		return "https://" + u.Host + string(pathRunes[:10]) + "…"
	}
	return "https://" + u.Host + "/…"
}

// discoverLocalIcsInDirs 扫描常见用户目录中近期下载或导出的 .ics/.ical 文件，供一键发现导入。
func discoverLocalIcsInDirs(dirs []string, limit int) []discoveredIcsFile {
	var found []discoveredIcsFile
	seen := make(map[string]bool)
	for _, dir := range dirs {
		if dir == "" {
			continue
		}
		entries, err := os.ReadDir(dir)
		if err != nil {
			continue
		}
		for _, e := range entries {
			if e.IsDir() {
				continue
			}
			ext := strings.ToLower(filepath.Ext(e.Name()))
			if ext != ".ics" && ext != ".ical" {
				continue
			}
			full := filepath.Join(dir, e.Name())
			key := strings.ToLower(full)
			if seen[key] {
				continue
			}
			info, err := e.Info()
			if err != nil || info.Size() == 0 || info.Size() > 4*1024*1024 {
				continue
			}
			seen[key] = true
			name := strings.TrimSuffix(e.Name(), filepath.Ext(e.Name()))
			found = append(found, discoveredIcsFile{Name: name, Path: full, ModTime: info.ModTime()})
		}
	}
	slices.SortFunc(found, func(a, b discoveredIcsFile) int { return b.ModTime.Compare(a.ModTime) })
	if limit > 0 && len(found) > limit {
		found = found[:limit]
	}
	return found
}

func (a *App) scanLocalIcsFiles() {
	home, _ := os.UserHomeDir()
	dirs := []string{}
	if home != "" {
		dirs = append(dirs,
			filepath.Join(home, "Downloads"),
			filepath.Join(home, "Desktop"),
			filepath.Join(home, "Documents"),
		)
	}
	a.calendarForm.localFiles = discoverLocalIcsInDirs(dirs, 4)
	a.calendarForm.scanned = true
}

func (a *App) calendarState60() (map[string]any, map[string]any) {
	state, _ := a.State["calendarSync"].(map[string]any)
	settings, _ := state["settings"].(map[string]any)
	if settings == nil {
		settings = map[string]any{
			"enabled":        false,
			"refreshMinutes": float64(15),
			"leadMinutes":    float64(15),
		}
	}
	return state, settings
}

func calendarList60(state map[string]any, key string) []map[string]any {
	raw, _ := state[key].([]any)
	out := make([]map[string]any, 0, len(raw))
	for _, item := range raw {
		if m, ok := item.(map[string]any); ok {
			out = append(out, m)
		}
	}
	return out
}

func (a *App) calendarHeader60(t *tokens60, right, y float32) {
	_, settings := a.calendarState60()
	enabled := settings["enabled"] == true
	Button60(t, tr(i18n.KeyUiCalendarSync9af29b73), right-122, y, 122, 32, tr(i18n.KeyUiCalendarSyncE7eb74e0), "add", 0, a.Connected, func() {
		a.importLocalIcsDialog()
	})
	Button60(t, tr(i18n.KeyUiCalendarSync3e0989c1), right-228, y, 98, 32, tr(i18n.KeyUiCalendarSyncB1a934b2), "", 1, a.Connected, func() {
		a.calendarForm.open = !a.calendarForm.open
		a.calendarForm.errMsg = ""
		a.Refresh()
	})
	Button60(t, tr(i18n.KeyUiCalendarSyncEab947a1), right-322, y, 86, 32, tr(i18n.KeyIslandCalSyncNow), "", 1, a.Connected && enabled, func() {
		a.command("calendarRefresh", map[string]any{})
	})
}

// importLocalIcsDialog 弹出 Windows 原生文件选择器，选中 .ics 后一键导入并自动开启同步。
func (a *App) importLocalIcsDialog() {
	if !a.Connected {
		a.pushToast(tr(i18n.KeyUiCalendarSyncBd6fcdc0))
		return
	}
	var owner uintptr
	if a.Win != nil {
		owner = a.Win.NativeHandle()
	}
	a.startAsync(func() {
		path, ok := pickLocalIcsFile(owner)
		if !ok || path == "" {
			return
		}
		a.applyAsync(func() {
			a.importLocalIcsPath(path)
		})
	})
}

func (a *App) importLocalIcsPath(fullPath string) {
	if !a.Connected {
		a.pushToast(tr(i18n.KeyUiCalendarSyncBd6fcdc0))
		return
	}
	id, err := newCalendarSourceID()
	if err != nil {
		a.pushToast(err.Error())
		return
	}
	base := filepath.Base(fullPath)
	name := strings.TrimSuffix(base, filepath.Ext(base))
	if name == "" {
		name = tr(i18n.KeyUiCalendarSync76c5a798)
	}
	payload := map[string]any{
		"id":      id,
		"name":    name,
		"url":     fullPath,
		"kind":    "file",
		"enabled": true,
	}
	_, settings := a.calendarState60()
	if settings["enabled"] != true {
		a.command("calendarConfigure", map[string]any{"enabled": true})
	}
	a.command("calendarSourceAdd", payload)
}

func (a *App) submitCalendarSourceForm() {
	f := &a.calendarForm
	if f.busy {
		return
	}
	name := strings.TrimSpace(f.name)
	rawURL := normalizeCalendarURL(f.rawURL)
	username := strings.TrimSpace(f.username)
	secret := f.secret
	if name == "" {
		f.errMsg = tr(i18n.KeyUiCalendarSyncA79ed0b6)
		a.Refresh()
		return
	}
	if err := validateCalendarSourceURL(rawURL); err != nil {
		f.errMsg = err.Error()
		a.Refresh()
		return
	}
	if strings.ContainsAny(username, "\r\n\x00") || strings.ContainsAny(secret, "\r\n\x00") {
		f.errMsg = tr(i18n.KeyUiCalendarSync67b84d8b)
		a.Refresh()
		return
	}
	if !a.Connected {
		f.errMsg = tr(i18n.KeyUiCalendarSyncBd6fcdc0)
		a.Refresh()
		return
	}
	id, err := newCalendarSourceID()
	if err != nil {
		f.errMsg = err.Error()
		a.Refresh()
		return
	}
	kind := "ics"
	if f.kindIdx == 1 {
		kind = "caldav"
	}
	payload := map[string]any{
		"id":       id,
		"name":     name,
		"url":      rawURL,
		"kind":     kind,
		"username": username,
		"enabled":  true,
	}

	if a.onCommand != nil {
		if secret != "" {
			if a.Data == "" {
				f.errMsg = tr(i18n.KeyUiCalendarSyncE9bf5f24)
				a.Refresh()
				return
			}
			if _, err := saveCalendarCredentialDPAPI(a.Data, id, username, secret); err != nil {
				f.errMsg = err.Error()
				a.Refresh()
				return
			}
		}
		f.reset()
		a.onCommand("calendarSourceAdd", payload)
		a.Refresh()
		return
	}

	f.busy = true
	f.errMsg = ""
	dataDir := a.Data
	_, settings := a.calendarState60()
	needEnable := settings["enabled"] != true
	a.Refresh()

	a.startAsync(func() {
		var dpapiPath string
		committed := false
		defer func() {
			if !committed && dpapiPath != "" {
				_ = os.Remove(dpapiPath)
			}
		}()
		if secret != "" {
			if dataDir == "" {
				a.applyAsync(func() {
					f.busy = false
					f.errMsg = tr(i18n.KeyUiCalendarSyncE9bf5f24)
				})
				return
			}
			savedPath, err := saveCalendarCredentialDPAPI(dataDir, id, username, secret)
			if err != nil {
				a.applyAsync(func() {
					f.busy = false
					f.errMsg = err.Error()
				})
				return
			}
			dpapiPath = savedPath
		}
		if needEnable {
			_, _ = island.Request("calendarConfigure", map[string]any{"enabled": true})
		}
		reply, err := island.Request("calendarSourceAdd", payload)
		if err != nil || reply["success"] != true {
			if dpapiPath != "" {
				_ = os.Remove(dpapiPath)
				dpapiPath = ""
			}
			a.applyAsync(func() {
				f.busy = false
				if err != nil {
					f.errMsg = tr(i18n.KeyUiCalendarSyncB1216300) + err.Error()
				} else {
					f.errMsg = stateString(reply, tr(i18n.KeyUiCalendarSync5b34f3db), "message")
				}
			})
			return
		}
		committed = true
		a.applyAsync(func() {
			f.reset()
			a.applyCommandReply("calendarSourceAdd", reply, nil)
		})
	}, func(any) {
		f.busy = false
		f.errMsg = tr(i18n.KeyUiCalendarSync25fb5f01)
		a.pushToast(f.errMsg)
	})
}

func (a *App) calendar60Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	if !a.calendarForm.scanned {
		a.scanLocalIcsFiles()
	}
	state, settings := a.calendarState60()
	sources := calendarList60(state, "sources")
	statuses := calendarList60(state, "statuses")
	upcoming := calendarList60(state, "upcomingEvents")
	const gap float32 = 16
	cursor := y

	// 1. 顶部总控与刷新/提醒频率设置卡
	cursor = a.calendarControlCard20(&t, state, settings, len(sources), len(upcoming), x, cursor, w) + gap

	importing := func() {
		cursor = a.calendarQuickImportCard20(&t, x, cursor, w) + gap
		if a.calendarForm.open {
			cursor = a.calendarFormCard20(&t, x, cursor, w) + gap
		}
	}
	if len(sources) == 0 || a.calendarForm.open {
		importing()
	}
	if w >= 760 {
		leftW := (w - gap) / 2
		cursor = max(a.calendarSourcesCard20(&t, sources, statuses, x, cursor, leftW),
			a.calendarUpcomingCard20(&t, upcoming, x+leftW+gap, cursor, leftW)) + gap
	} else {
		cursor = a.calendarUpcomingCard20(&t, upcoming, x, cursor, w) + gap
		cursor = a.calendarSourcesCard20(&t, sources, statuses, x, cursor, w) + gap
	}
	if len(sources) > 0 && !a.calendarForm.open {
		importing()
	}
	return cursor
}

// calendarQuickImportCard20 渲染一站式平台导入卡片网格 + 本机 .ics 文件自动发现条。
func (a *App) calendarQuickImportCard20(t *tokens60, x, y, w float32) float32 {
	type preset struct {
		name, badge, defName, defURL, guideURL, hint string
		kindIdx                                      int
		dot                                          uint32
		isFile                                       bool
	}
	presets := []preset{
		{tr(i18n.KeyUiCalendarSyncD86893d7), tr(i18n.KeyUiCalendarSyncFd78d95b), "", "", "", tr(i18n.KeyUiCalendarSync7df887e4), 0, 0x0080FF, true},
		{"Apple iCloud", "CalDAV", tr(i18n.KeyUiCalendarSync141d5912), "https://caldav.icloud.com/", "https://account.apple.com/", tr(i18n.KeyUiCalendarSync2c72278d), 1, 0x5856D6, false},
		{tr(i18n.KeyUiCalendarSync07f78aa4), "ICS", tr(i18n.KeyUiCalendarSync07f78aa4), "", "https://www.feishu.cn/calendar", tr(i18n.KeyUiCalendarSyncD903f688), 0, 0x00A1FF, false},
		{"Outlook / 365", "ICS", tr(i18n.KeyUiCalendarSyncCfaab2eb), "", "https://outlook.live.com/calendar/0/options/calendar/SharedCalendars", tr(i18n.KeyUiCalendarSyncF376dd22), 0, 0x0078D4, false},
		{tr(i18n.KeyUiCalendarSync947b3c19), "ICS", tr(i18n.KeyUiCalendarSync947b3c19), "", "https://calendar.google.com/calendar/u/0/r/settings", tr(i18n.KeyUiCalendarSync09dbc13e), 0, 0x34A853, false},
		{tr(i18n.KeyUiCalendarSync484d3cb0), "ICS", tr(i18n.KeyUiCalendarSync97be0897), "", "", tr(i18n.KeyUiCalendarSync3af061dd), 0, 0xFF9500, false},
	}

	cols := 3
	if w < 660 {
		cols = 2
	}
	const gap float32 = 12
	cardW := (w - 44 - gap*float32(cols-1)) / float32(cols)
	const tileH float32 = 76
	rows := (len(presets) + cols - 1) / cols
	gridH := float32(rows)*tileH + float32(rows-1)*gap

	localFiles := a.calendarForm.localFiles
	localH := float32(0)
	if len(localFiles) > 0 {
		localH = 46
	}
	totalH := 56 + gridH + localH + 18
	card60(t, x, y, w, totalH, themes.RadiusCard60)

	heading60(tr(i18n.KeyUiCalendarSync8b076220), x+22, y+18, 15, t.text, 240)
	Button60(t, tr(i18n.KeyUiCalendarSync233b868a), x+w-132, y+14, 110, 28, tr(i18n.KeyUiCalendarSyncF791d952), "", 1, true, func() {
		a.scanLocalIcsFiles()
		if len(a.calendarForm.localFiles) == 0 {
			a.pushToast(tr(i18n.KeyUiCalendarSync13fd3e17))
		} else {
			a.pushToast(fmt.Sprintf(tr(i18n.KeyUiCalendarSync1c346a84), len(a.calendarForm.localFiles)))
		}
		a.Refresh()
	})

	for i, pv := range presets {
		pv := pv
		col, row := i%cols, i/cols
		px := x + 22 + float32(col)*(cardW+gap)
		py := y + 54 + float32(row)*(tileH+gap)

		// TODO(mygo 1.0): .Left(px) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(py) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(cardW) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		btn := ui.ButtonBase().Key("cal-preset-"+strconv.Itoa(i)).Style(style.Position(style.Absolute), style.Left(px), style.Top(py), style.Width(cardW), style.Height(tileH), style.Radius(themes.RadiusInset60), style.Background(Col(t.inset)), style.Hover(style.Background(Col(t.rowActive))), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiCalendarSync80a66d3c) + pv.name)
		btn.OnClick(func() {
			if pv.isFile {
				a.importLocalIcsDialog()
			} else {
				f := &a.calendarForm
				f.open = true
				f.kindIdx = pv.kindIdx
				f.name = pv.defName
				if pv.defURL != "" && f.rawURL == "" {
					f.rawURL = pv.defURL
				}
				f.guideURL = pv.guideURL
				f.guideHint = pv.hint
				f.errMsg = ""
				a.Refresh()
			}
		})
		btn.Children(func() {
			// TODO(mygo 1.0): .Background(Col(pv.dot)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(14), style.Top(16), style.Width(9), style.Height(9), style.Radius(4.5), style.Background(Col(pv.dot))).IgnoreInput(true)
			heading60(pv.name, 30, 12, 13.5, t.text, max(float32(60), cardW-92)).Style(style.Overflow(style.Clip)).IgnoreInput(true)
			chip60(t, pv.badge, cardW-64, 11, 52, 20, pv.dot, false)
			label60(pv.hint, 14, 42, 11.5, t.secondary, 400, cardW-28).Style(style.Overflow(style.Clip)).IgnoreInput(true)
		})
	}

	// 若本机下载/桌面/文档目录自动发现了 .ics 文件，展示一行一键导入胶囊
	if len(localFiles) > 0 {
		ly := y + 54 + gridH + 14
		label60(tr(i18n.KeyUiCalendarSync9eceab11), x+22, ly+7, 12, t.blue, 600, 68)
		lx := x + 90
		for _, lf := range localFiles {
			lf := lf
			tag := lf.Name + ".ics"
			bw := min(float32(190), max(float32(96), float32(len([]rune(tag))*8+24)))
			if lx+bw > x+w-20 {
				break
			}
			Button60(t, tr(i18n.KeyUiCalendarSync9e32a399)+tag, lx, ly, bw, 28, tag, "add", 1, a.Connected, func() {
				a.importLocalIcsPath(lf.Path)
			})
			lx += bw + 8
		}
	}
	return y + totalH
}

func (a *App) calendarControlCard20(t *tokens60, state, settings map[string]any, srcCount, upCount int, x, y, w float32) float32 {
	const h float32 = 116
	card60(t, x, y, w, h, themes.RadiusCard60)

	enabled := settings["enabled"] == true
	pending := state["pending"] == true
	lastErr := stateString(state, "", "lastError")
	lastSync, _ := stateFloat(state, "lastSyncSec")

	heading60(tr(i18n.KeyUiCalendarSyncBe23080c), x+22, y+18, 15, t.text, 240)
	sub := fmt.Sprintf(tr(i18n.KeyUiCalendarSync084bbf16), srcCount, upCount)
	subCol := t.secondary
	if pending {
		sub = tr(i18n.KeyUiCalendarSyncD0f7520f)
		subCol = t.blue
	} else if lastErr != "" {
		sub = tr(i18n.KeyUiCalendarSync056f41b6) + lastErr
		subCol = t.red
	} else if lastSync > 0 {
		sub += tr(i18n.KeyUiCalendarSyncD665a1ca) + time.Unix(int64(lastSync), 0).Local().Format("15:04")
	}
	label60(sub, x+22, y+42, 12, subCol, 400, max(float32(140), w-180)).Style(style.Overflow(style.Clip))

	label60(tr(i18n.KeyUiCalendarSync1334e2b7), x+w-148, y+22, 13, t.text, 500, 68)
	toggle60(t, x+w-66, y+20, enabled, func() {
		if a.Connected {
			a.command("calendarConfigure", map[string]any{"enabled": !enabled})
		}
	}).Disabled(!a.Connected)

	rule60(t, x+22, y+64, w-44)

	refreshMin := 15
	if v, ok := stateFloat(settings, "refreshMinutes"); ok {
		refreshMin = int(math.Round(v))
	}
	leadMin := 15
	if v, ok := stateFloat(settings, "leadMinutes"); ok {
		leadMin = int(math.Round(v))
	}

	refreshOpts := []int{5, 15, 30, 60}
	refreshLabels := []string{tr(i18n.KeyUiCalendarSync9b87f09b), tr(i18n.KeyUiCalendarSync54252b90), tr(i18n.KeyUiCalendarSync08477099), tr(i18n.KeyUiCalendarSync5862af51)}
	refreshIdx := -1
	for i, v := range refreshOpts {
		if v == refreshMin {
			refreshIdx = i
			break
		}
	}
	leadOpts := []int{5, 10, 15, 30}
	leadLabels := []string{tr(i18n.KeyUiCalendarSync0283e9ef), tr(i18n.KeyUiCalendarSync465b6419), tr(i18n.KeyUiCalendarSyncAa09ca1f), tr(i18n.KeyUiCalendarSync217f8f4d)}
	leadIdx := -1
	for i, v := range leadOpts {
		if v == leadMin {
			leadIdx = i
			break
		}
	}

	label60(tr(i18n.KeyUiCalendarSync42d5fbc7), x+22, y+80, 12, t.secondary, 500, 56)
	seg1W := min(float32(236), max(float32(160), (w-180)*0.44))
	segmented60(t, refreshLabels, x+82, y+74, seg1W, 30, refreshIdx, func(i int) {
		if a.Connected {
			a.command("calendarConfigure", map[string]any{"refreshMinutes": refreshOpts[i]})
		}
	})

	leadX := x + 82 + seg1W + 20
	if leadX+260 <= x+w-20 {
		label60(tr(i18n.KeyUiCalendarSync44327727), leadX, y+80, 12, t.secondary, 500, 56)
		seg2W := min(float32(288), x+w-22-(leadX+60))
		segmented60(t, leadLabels, leadX+60, y+74, seg2W, 30, leadIdx, func(i int) {
			if a.Connected {
				a.command("calendarConfigure", map[string]any{"leadMinutes": leadOpts[i]})
			}
		})
	}
	return y + h
}

func (a *App) calendarFormCard20(t *tokens60, x, y, w float32) float32 {
	f := &a.calendarForm
	const h float32 = 256
	card60(t, x, y, w, h, themes.RadiusCard60)

	heading60(tr(i18n.KeyUiCalendarSyncBe8ca69b), x+22, y+18, 15, t.text, 220)
	if f.guideURL != "" {
		gURL := f.guideURL
		Button60(t, tr(i18n.KeyUiCalendarSync745be603), x+w-346, y+14, 132, 30, tr(i18n.KeyUiCalendarSync3c3e2b5d), "", 1, true, func() {
			if err := quotaOpenLogin(gURL); err != nil {
				a.pushToast(err.Error())
			}
		})
	}
	segmented60(t, []string{tr(i18n.KeyUiCalendarSyncBd130c2d), "CalDAV"}, x+w-204, y+14, 182, 30, f.kindIdx, func(i int) {
		f.kindIdx = i
	})

	const gap float32 = 14
	colW := (w - 44 - gap) / 2

	label60(tr(i18n.KeyUiCalendarSync7252ae99), x+22, y+56, 12, t.secondary, 500, colW)
	nameSig := ui.NewSignal(f.name)
	ui.Effect(func() { f.name = nameSig.Get() })
	ui.TextInput(nameSig).
		Placeholder(tr(i18n.KeyUiCalendarSync0c0094dd)).Key("cal-input-name").Style(style.Position(style.Absolute), style.Left(x+22), style.Top(y+76), style.Width(colW), style.Height(36), style.Radius(themes.RadiusControl60), style.Background(Col(t.surface)), style.BorderWidth(1), hairline60(t), style.Font(UIFont), style.FontSize(13), style.TextColor(Col(t.text))).
		Label(tr(i18n.KeyUiCalendarSync7252ae99))

	label60(tr(i18n.KeyUiCalendarSync209452eb), x+22+colW+gap, y+56, 12, t.secondary, 500, colW-82).Style(style.Overflow(style.Clip))
	Button60(t, tr(i18n.KeyUiCalendarSync9ee97c85), x+w-96, y+52, 74, 22, tr(i18n.KeyUiCalendarSync0f0307ec), "", 1, true, func() {
		if clip := readClipboardText(); clip != "" {
			f.rawURL = normalizeCalendarURL(clip)
			f.errMsg = ""
			a.pushToast(tr(i18n.KeyUiCalendarSync30f36087))
			a.Refresh()
		} else {
			a.pushToast(tr(i18n.KeyWidgetClipIsEmpty))
		}
	})
	urlSig := ui.NewSignal(f.rawURL)
	ui.Effect(func() { f.rawURL = urlSig.Get() })
	ui.TextInput(urlSig).
		Placeholder(tr(i18n.KeyUiCalendarSyncEee18eec)).Key("cal-input-url").Style(style.Position(style.Absolute), style.Left(x+22+colW+gap), style.Top(y+76), style.Width(colW), style.Height(36), style.Radius(themes.RadiusControl60), style.Background(Col(t.surface)), style.BorderWidth(1), hairline60(t), style.Font(UIFont), style.FontSize(13), style.TextColor(Col(t.text))).
		Label(tr(i18n.KeyUiCalendarSyncD8d21579))

	label60(tr(i18n.KeyUiCalendarSyncF16d9fa6), x+22, y+124, 12, t.secondary, 500, colW)
	userSig := ui.NewSignal(f.username)
	ui.Effect(func() { f.username = userSig.Get() })
	ui.TextInput(userSig).
		Placeholder(tr(i18n.KeyUiCalendarSync6da2b6ab)).Key("cal-input-user").Style(style.Position(style.Absolute), style.Left(x+22), style.Top(y+144), style.Width(colW), style.Height(36), style.Radius(themes.RadiusControl60), style.Background(Col(t.surface)), style.BorderWidth(1), hairline60(t), style.Font(UIFont), style.FontSize(13), style.TextColor(Col(t.text))).
		Label(tr(i18n.KeyUiCalendarSync494b4c61))

	label60(tr(i18n.KeyUiCalendarSync5a36427e), x+22+colW+gap, y+124, 12, t.secondary, 500, colW)
	secretSig := ui.NewSignal(f.secret)
	ui.Effect(func() { f.secret = secretSig.Get() })
	ui.TextInput(secretSig).
		Placeholder(tr(i18n.KeyUiCalendarSync1dfe2007)).Key("cal-input-secret").Style(style.Position(style.Absolute), style.Left(x+22+colW+gap), style.Top(y+144), style.Width(colW), style.Height(36), style.Radius(themes.RadiusControl60), style.Background(Col(t.surface)), style.BorderWidth(1), hairline60(t), style.Font(UIFont), style.FontSize(13), style.TextColor(Col(t.text))).
		Label(tr(i18n.KeyUiCalendarSync2f733816))

	hint := tr(i18n.KeyUiCalendarSync00aa9a9c)
	if f.guideHint != "" {
		hint = f.guideHint
	}
	if f.errMsg != "" {
		label60(f.errMsg, x+22, y+202, 12, t.red, 500, max(float32(120), w-220)).Style(style.Overflow(style.Clip))
	} else {
		label60(hint, x+22, y+202, 12, t.muted, 400, max(float32(120), w-220)).Style(style.Overflow(style.Clip))
	}

	Button60(t, tr(i18n.KeyUiCalendarSyncF0b4a7b7), x+w-190, y+196, 74, 34, tr(i18n.KeyUiBackupPanel4d0b4688), "", 1, !f.busy, func() {
		f.reset()
		a.Refresh()
	})
	saveText := tr(i18n.KeyUiCalendarSyncFadf24db)
	if f.busy {
		saveText = tr(i18n.KeyUiCalendarSyncA032e8fd)
	}
	Button60(t, tr(i18n.KeyUiCalendarSync02c5c073), x+w-108, y+196, 86, 34, saveText, "", 0, !f.busy, func() {
		a.submitCalendarSourceForm()
	})
	return y + h
}

func (a *App) calendarSourcesCard20(t *tokens60, sources, statuses []map[string]any, x, y, w float32) float32 {
	statusByID := make(map[string]map[string]any, len(statuses))
	for _, st := range statuses {
		if id := stateString(st, "", "id"); id != "" {
			statusByID[id] = st
		}
	}

	const headerH float32 = 64
	const rowH float32 = 72
	bodyH := float32(160)
	if len(sources) > 0 {
		bodyH = float32(len(sources))*rowH + 16
	}
	h := max(float32(280), headerH+bodyH)
	card60(t, x, y, w, h, themes.RadiusCard60)

	heading60(fmt.Sprintf(tr(i18n.KeyUiCalendarSyncBe45359c), len(sources)), x+22, y+20, 15, t.text, w-120).Style(style.Overflow(style.Clip))
	if len(sources) == 0 {
		// TODO(mygo 1.0): .Height(h - 82) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		centered60(tr(i18n.KeyUiCalendarSync546839bc), x+24, y+124, w-48, 24, 14, t.text, 600)
		centered60(tr(i18n.KeyUiCalendarSync13ea7daa), x+28, y+154, w-56, 22, 12, t.secondary, 400)
		Button60(t, tr(i18n.KeyUiCalendarSync5a9b5bbf), x+(w-148)/2, y+192, 148, 34, tr(i18n.KeyUiCalendarSyncB7336252), "add", 0, a.Connected, func() {
			a.importLocalIcsDialog()
		})
		return y + h
	}

	for i, src := range sources {
		ry := y + headerH + float32(i)*rowH
		if i > 0 {
			rule60(t, x+22, ry, w-44)
		}
		id := stateString(src, "", "id")
		name := stateString(src, tr(i18n.KeyUiCalendarSyncAc2e48e6), "name")
		kindRaw := stateString(src, "ics", "kind")
		kindLabel := strings.ToUpper(kindRaw)
		if strings.EqualFold(kindRaw, "file") {
			kindLabel = tr(i18n.KeyWidgetClockLocal)
		}
		rawURL := stateString(src, "", "url")
		hasCred := src["hasCredential"] == true

		st := statusByID[id]
		stText := maskCalendarURL(rawURL, kindRaw)
		stCol := t.secondary
		if st != nil {
			if errMsg := stateString(st, "", "error"); errMsg != "" {
				stText = tr(i18n.KeyUiCalendarSyncC5c4c116) + errMsg
				stCol = t.red
			} else if cnt, ok := stateFloat(st, "eventCount"); ok {
				stText = fmt.Sprintf(tr(i18n.KeyUiCalendarSync7d9f2c77), maskCalendarURL(rawURL, kindRaw), int(cnt))
			}
		}
		if hasCred {
			stText += tr(i18n.KeyUiCalendarSyncB5b6cacc)
		}

		heading60(name, x+22, ry+14, 14, t.text, max(float32(80), w-172)).Style(style.Overflow(style.Clip))
		chip60(t, kindLabel, x+w-142, ry+14, 56, 22, t.blue, false)
		Button60(t, tr(i18n.KeyUiCalendarSyncCb485260)+name, x+w-80, ry+20, 58, 30, tr(i18n.KeyUiCalendarSync2f752c00), "", 1, a.Connected, func() {
			a.command("calendarSourceRemove", map[string]any{"id": id})
		})
		label60(stText, x+22, ry+40, 12, stCol, 400, max(float32(100), w-114)).Style(style.Overflow(style.Clip))
	}
	return y + h
}

func (a *App) calendarUpcomingCard20(t *tokens60, upcoming []map[string]any, x, y, w float32) float32 {
	const headerH float32 = 64
	const rowH float32 = 76
	bodyH := float32(160)
	if len(upcoming) > 0 {
		bodyH = float32(len(upcoming))*rowH + 16
	}
	h := max(float32(280), headerH+bodyH)
	card60(t, x, y, w, h, themes.RadiusCard60)

	heading60(fmt.Sprintf(tr(i18n.KeyUiCalendarSyncF92e8d57), len(upcoming)), x+22, y+20, 15, t.text, w-44).Style(style.Overflow(style.Clip))
	if len(upcoming) == 0 {
		// TODO(mygo 1.0): .Height(h - 82) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		centered60(tr(i18n.KeyUiCalendarSync677ce7f8), x+24, y+138, w-48, 24, 14, t.secondary, 500)
		centered60(tr(i18n.KeyUiCalendarSync22d394d8), x+24, y+168, w-48, 22, 12, t.muted, 400)
		return y + h
	}

	for i, ev := range upcoming {
		ry := y + headerH + float32(i)*rowH
		if i > 0 {
			rule60(t, x+22, ry, w-44)
		}
		summary := stateString(ev, tr(i18n.KeyIslandCalUntitled), "summary")
		timeRange := stateString(ev, "", "timeRange")
		location := stateString(ev, "", "location")
		countdown := stateString(ev, "", "countdown")
		meetingURL := stateString(ev, "", "meetingUrl")
		ongoing := ev["ongoing"] == true

		meta := timeRange
		if location != "" {
			if meta != "" {
				meta += " · "
			}
			meta += location
		}
		cdCol := t.blue
		if ongoing {
			cdCol = t.green
		}

		rightW := float32(96)
		if meetingURL != "" {
			rightW = 170
			u := meetingURL
			Button60(t, tr(i18n.KeyUiCalendarSync3d0cb4b9)+summary, x+w-84, ry+22, 64, 30, tr(i18n.KeyUiCalendarSync32b6ab06), "", 0, true, func() {
				if err := validateCalendarSourceURL(u); err != nil {
					a.pushToast(tr(i18n.KeyUiCalendarSync5957c6fc) + err.Error())
					return
				}
				if err := quotaOpenLogin(u); err != nil {
					a.pushToast(err.Error())
				}
			})
			rightLabel60(countdown, x+w-178, ry+28, 86, 12, cdCol, true)
		} else {
			rightLabel60(countdown, x+w-112, ry+28, 90, 12, cdCol, true)
		}

		textMaxW := max(float32(100), w-44-rightW)
		heading60(summary, x+22, ry+14, 14, t.text, textMaxW).Style(style.Overflow(style.Clip))
		label60(meta, x+22, ry+42, 12, t.secondary, 400, textMaxW).Style(style.Overflow(style.Clip))
	}
	return y + h
}
