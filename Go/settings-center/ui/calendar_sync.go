package ui

import (
	"crypto/rand"
	"encoding/hex"
	"errors"
	"fmt"
	"net"
	"net/url"
	"strings"

	"dotisle/settings/island"
	"github.com/egoist/mygo/ui"
)

type calendarFormState struct {
	open     bool
	name     string
	kind     string // "ics" | "caldav"
	url      string
	username string
	secret   string
	errMsg   string
	busy     bool
}

func isValidCalendarSourceID(id string) bool {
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

func newCalendarSourceID() string {
	var b [6]byte
	_, _ = rand.Read(b[:])
	return "cal-" + hex.EncodeToString(b[:])
}

func isPublicCalendarIP(ip net.IP) bool {
	if ip == nil {
		return false
	}
	if v4 := ip.To4(); v4 != nil {
		ip = v4
		if ip[0] == 0 || ip[0] == 10 || ip[0] == 127 || ip[0] >= 224 {
			return false
		}
		if ip[0] == 100 && (ip[1]&0xC0) == 64 {
			return false // CGNAT 100.64.0.0/10
		}
		if ip[0] == 169 && ip[1] == 254 {
			return false // link-local
		}
		if ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31 {
			return false // RFC1918
		}
		if ip[0] == 192 && ip[1] == 168 {
			return false // RFC1918
		}
		if ip[0] == 192 && ip[1] == 0 && (ip[2] == 0 || ip[2] == 2) {
			return false
		}
		if ip[0] == 198 && (ip[1] == 18 || ip[1] == 19) {
			return false
		}
		return true
	}
	if ip.IsUnspecified() || ip.IsLoopback() || ip.IsLinkLocalUnicast() ||
		ip.IsLinkLocalMulticast() || ip.IsMulticast() || ip.IsPrivate() {
		return false
	}
	// NAT64 64:ff9b::/96
	if len(ip) == net.IPv6len && ip[0] == 0x00 && ip[1] == 0x64 && ip[2] == 0xff && ip[3] == 0x9b {
		zeroMid := true
		for i := 4; i < 12; i++ {
			if ip[i] != 0 {
				zeroMid = false
				break
			}
		}
		if zeroMid {
			return isPublicCalendarIP(net.IP(ip[12:16]))
		}
	}
	return true
}

// validateCalendarSourceURL 与 C++ calendar_sync.cpp 的 validateCalendarUrl 保持完全一致的前置校验。
func validateCalendarSourceURL(raw string) error {
	trimmed := strings.TrimSpace(raw)
	if trimmed == "" || len(trimmed) > 2048 {
		return errors.New("请输入有效的 https:// 日历地址")
	}
	for i := 0; i < len(trimmed); i++ {
		if trimmed[i] <= 0x20 || trimmed[i] == 0x7f {
			return errors.New("日历地址包含非法空白或控制字符")
		}
	}
	u, err := url.Parse(trimmed)
	if err != nil || !strings.EqualFold(u.Scheme, "https") {
		return errors.New("仅允许 https:// 安全协议，已拒绝非安全地址")
	}
	if u.User != nil {
		return errors.New("禁止在 URL 中嵌入明文凭据，请使用下方安全凭据栏")
	}
	host := strings.TrimSuffix(strings.ToLower(u.Hostname()), ".")
	if host == "" {
		return errors.New("日历地址缺少服务器主机名")
	}
	if host == "localhost" || host == "ip6-localhost" || host == "ip6-loopback" ||
		strings.HasSuffix(host, ".localhost") || strings.HasSuffix(host, ".local") ||
		strings.HasSuffix(host, ".internal") || strings.HasSuffix(host, ".home.arpa") {
		return errors.New("禁止访问本机或内网保留域名")
	}
	if ip := net.ParseIP(host); ip != nil {
		if !isPublicCalendarIP(ip) {
			return errors.New("禁止访问回环、链路本地或私有内网 IP 地址")
		}
		return nil
	}
	if !strings.Contains(host, ".") {
		return errors.New("禁止访问无后缀内网主机名")
	}
	return nil
}

func maskCalendarURL(raw string) string {
	u, err := url.Parse(strings.TrimSpace(raw))
	if err != nil || u.Host == "" {
		return raw
	}
	p := u.Path
	if len(p) > 24 {
		p = p[:16] + "…"
	}
	if p == "" {
		p = "/"
	}
	return "https://" + u.Host + p
}

func buildCalendarConfigurePayload(enabled *bool, refreshMin *int, leadMin *int) map[string]any {
	out := map[string]any{}
	if enabled != nil {
		out["enabled"] = *enabled
	}
	if refreshMin != nil {
		v := *refreshMin
		if v < 1 {
			v = 1
		} else if v > 1440 {
			v = 1440
		}
		out["refreshMinutes"] = v
	}
	if leadMin != nil {
		v := *leadMin
		if v < 1 {
			v = 1
		} else if v > 180 {
			v = 180
		}
		out["leadMinutes"] = v
	}
	return out
}

func buildCalendarSourceAddPayload(id, name, kind, rawURL, username string, enabled bool) map[string]any {
	if kind != "caldav" {
		kind = "ics"
	}
	payload := map[string]any{
		"id":      strings.TrimSpace(id),
		"name":    strings.TrimSpace(name),
		"kind":    kind,
		"url":     strings.TrimSpace(rawURL),
		"enabled": enabled,
	}
	if u := strings.TrimSpace(username); u != "" {
		payload["username"] = u
	}
	return payload
}

func (a *App) calendarState60() (map[string]any, map[string]any) {
	var root map[string]any
	if a != nil && a.State != nil {
		root, _ = a.State["calendarSync"].(map[string]any)
	}
	if root == nil {
		root = map[string]any{}
	}
	settings, _ := root["settings"].(map[string]any)
	if settings == nil {
		if raw, ok := a.settings()["CalendarSync"].(map[string]any); ok {
			settings = raw
		} else {
			settings = map[string]any{}
		}
	}
	return root, settings
}

func calendarMapList(root map[string]any, key string) []map[string]any {
	raw, _ := root[key].([]any)
	out := make([]map[string]any, 0, len(raw))
	for _, item := range raw {
		if m, ok := item.(map[string]any); ok {
			out = append(out, m)
		}
	}
	return out
}

func calendarIntField(m map[string]any, key string, fallback int) int {
	if v, ok := stateFloat(m, key); ok {
		return int(v + 0.5)
	}
	return fallback
}

func (a *App) sendCalendarCommand(command string, payload map[string]any) {
	if a.onCommand != nil {
		a.onCommand(command, payload)
		return
	}
	if !a.Connected {
		return
	}
	a.startAsync(func() {
		reply, err := island.Request(command, payload)
		a.applyAsync(func() {
			a.applyCommandReply(command, reply, err)
		})
	})
}

func (a *App) submitCalendarSourceForm() {
	f := &a.calendarForm
	if f.busy {
		return
	}
	name := strings.TrimSpace(f.name)
	rawURL := strings.TrimSpace(f.url)
	kind := f.kind
	if kind != "caldav" {
		kind = "ics"
	}
	if name == "" {
		f.errMsg = "请输入日历源名称"
		return
	}
	if err := validateCalendarSourceURL(rawURL); err != nil {
		f.errMsg = err.Error()
		return
	}
	id := newCalendarSourceID()
	username := strings.TrimSpace(f.username)
	secret := f.secret
	if secret != "" && a.Data != "" {
		if err := saveCalendarCredentialDPAPI(a.Data, id, username, secret); err != nil {
			f.errMsg = "凭据加密保存失败：" + err.Error()
			return
		}
	}
	payload := buildCalendarSourceAddPayload(id, name, kind, rawURL, username, true)
	f.errMsg = ""
	f.open = false
	f.name = ""
	f.url = ""
	f.username = ""
	f.secret = ""
	a.sendCalendarCommand("calendarSourceAdd", payload)
}

func (a *App) calendarHeader60(c *ui.Context, t *tokens60, right float32) {
	root, _ := a.calendarState60()
	pending := root["pending"] == true
	syncLabel := "立即同步"
	if pending {
		syncLabel = "同步中…"
	}
	Button60(c, t, "添加日历源", right-112, 16, 112, 32, "添加日历源", "plus", 0, true, func() {
		a.calendarForm.open = !a.calendarForm.open
		if a.calendarForm.kind == "" {
			a.calendarForm.kind = "ics"
		}
		a.calendarForm.errMsg = ""
		a.Refresh()
	})
	Button60(c, t, "立即同步日历", right-220, 16, 98, 32, syncLabel, "", 1, !pending, func() {
		a.sendCalendarCommand("calendarRefresh", map[string]any{})
	})
}

func (a *App) calendar60Page(c *ui.Context, x, y, w float32) float32 {
	t := theme60(&a.Palette)
	root, settings := a.calendarState60()
	enabled := settings["enabled"] == true
	refreshMin := calendarIntField(settings, "refreshMinutes", 15)
	leadMin := calendarIntField(settings, "leadMinutes", 15)
	sources := calendarMapList(root, "sources")
	statuses := calendarMapList(root, "statuses")
	upcoming := calendarMapList(root, "upcomingEvents")
	lastErr, _ := root["lastError"].(string)

	// 1. 顶部总览与总开关卡
	topH := float32(96)
	card60(c, &t, x, y, w, topH, 16)
	iconWrap := ui.Box(c).Absolute().Left(x + 22).Top(y + 24).Width(48).Height(48).Radius(14).
		Background(AlphaCol(t.blue, 0.12)).IgnoreInput(true)
	iconWrap.Children(func() {
		icon60(c, "calendar", 14, 14, 20, t.blue)
	})
	subText := "仅支持公网 HTTPS 订阅源与 CalDAV，凭据经 Windows DPAPI 隔离加密保存"
	if len(sources) > 0 {
		subText = fmt.Sprintf("已配置 %d 个日历源 · 每 %d 分钟同步，提前 %d 分钟在灵动岛倒计时提醒", len(sources), refreshMin, leadMin)
	}
	heading60(c, "ICS / CalDAV 日历同步", x+84, y+22, 16, t.text, w-290)
	label60(c, subText, x+84, y+49, 12, t.secondary, 400, w-290)
	label60(c, "同步开关", x+w-156, y+38, 13, t.secondary, 500, 72)
	toggle60(c, &t, x+w-70, y+36, enabled, func() {
		next := !enabled
		a.sendCalendarCommand("calendarConfigure", buildCalendarConfigurePayload(&next, nil, nil))
	})
	curY := y + topH + 16

	// 2. 同步与提前提醒策略卡
	policyH := float32(156)
	card60(c, &t, x, curY, w, policyH, 16)
	heading60(c, "同步与提醒策略", x+22, curY+18, 15, t.text, 240)
	refreshOpts := []int{5, 15, 30, 60}
	refreshLabels := []string{"5 分钟", "15 分钟", "30 分钟", "60 分钟"}
	refreshIdx := 1
	for i, v := range refreshOpts {
		if v == refreshMin {
			refreshIdx = i
			break
		}
	}
	label60(c, "刷新间隔", x+22, curY+56, 13, t.secondary, 500, 96)
	chipSelectRow60(c, &t, "cal-refresh", refreshLabels, refreshIdx, x+124, curY+50, min(float32(360), w-146), 30, 8, func(i int) {
		v := refreshOpts[i]
		a.sendCalendarCommand("calendarConfigure", buildCalendarConfigurePayload(nil, &v, nil))
	})

	leadOpts := []int{5, 10, 15, 30, 60}
	leadLabels := []string{"5 分钟", "10 分钟", "15 分钟", "30 分钟", "60 分钟"}
	leadIdx := 2
	for i, v := range leadOpts {
		if v == leadMin {
			leadIdx = i
			break
		}
	}
	label60(c, "提前提醒", x+22, curY+104, 13, t.secondary, 500, 96)
	chipSelectRow60(c, &t, "cal-lead", leadLabels, leadIdx, x+124, curY+98, min(float32(430), w-146), 30, 8, func(i int) {
		v := leadOpts[i]
		a.sendCalendarCommand("calendarConfigure", buildCalendarConfigurePayload(nil, nil, &v))
	})
	curY += policyH + 16

	// 3. 新增日历源表单卡（展开态）
	if a.calendarForm.open {
		f := &a.calendarForm
		if f.kind == "" {
			f.kind = "ics"
		}
		formH := float32(288)
		if f.errMsg != "" {
			formH += 24
		}
		card60(c, &t, x, curY, w, formH, 16)
		heading60(c, "新增 ICS / CalDAV 日历源", x+22, curY+18, 15, t.text, 280)
		kindIdx := 0
		if f.kind == "caldav" {
			kindIdx = 1
		}
		chipSelectRow60(c, &t, "cal-kind", []string{"ICS 订阅", "CalDAV"}, kindIdx, x+w-202, curY+14, 180, 28, 8, func(i int) {
			if i == 1 {
				f.kind = "caldav"
			} else {
				f.kind = "ics"
			}
			a.Refresh()
		})

		fieldW := w - 44
		c.Key("cal-input-name")
		ui.TextInput(c, &f.name).Absolute().Left(x + 22).Top(curY + 56).Width(fieldW).Height(36).
			Label("日历源名称").Placeholder("名称（例如：工作日程）")
		c.Key("cal-input-url")
		ui.TextInput(c, &f.url).Absolute().Left(x + 22).Top(curY + 102).Width(fieldW).Height(36).
			Label("HTTPS 日历地址").Placeholder("仅允许公网 https:// 地址")

		halfW := (fieldW - 12) / 2
		c.Key("cal-input-user")
		ui.TextInput(c, &f.username).Absolute().Left(x + 22).Top(curY + 148).Width(halfW).Height(36).
			Label("用户名（可选）").Placeholder("用户名（可选）")
		c.Key("cal-input-secret")
		ui.TextInput(c, &f.secret).Absolute().Left(x + 22 + halfW + 12).Top(curY + 148).Width(halfW).Height(36).
			Label("密码或令牌（可选，DPAPI 加密）").Placeholder("密码/应用令牌（DPAPI 加密）").Password()

		btnY := curY + 200
		if f.errMsg != "" {
			label60(c, f.errMsg, x+22, curY+194, 12, t.red, 500, fieldW)
			btnY = curY + 222
		}
		label60(c, "凭据仅通过 Windows DPAPI 加密存于本机，绝不明文落盘。", x+22, btnY+8, 12, t.secondary, 400, w-250)
		Button60(c, &t, "取消新增日历源", x+w-196, btnY, 76, 32, "取消", "", 1, true, func() {
			f.open = false
			f.errMsg = ""
			f.secret = ""
			a.Refresh()
		})
		Button60(c, &t, "保存日历源", x+w-110, btnY, 88, 32, "保存", "", 0, true, func() {
			a.submitCalendarSourceForm()
		})
		curY += formH + 16
	}

	// 4. 已配置日历源列表卡
	statusByID := make(map[string]map[string]any, len(statuses))
	for _, st := range statuses {
		if id, ok := st["id"].(string); ok {
			statusByID[id] = st
		}
	}
	listH := float32(104)
	if len(sources) > 0 {
		listH = 56 + float32(len(sources))*64 + 12
	}
	card60(c, &t, x, curY, w, listH, 16)
	heading60(c, fmt.Sprintf("已配置日历源（%d）", len(sources)), x+22, curY+18, 15, t.text, 260)
	if len(sources) == 0 {
		label60(c, "尚未配置日历源。点击右上角「添加日历源」添加 HTTPS ICS 或 CalDAV 订阅。", x+22, curY+56, 12.5, t.secondary, 400, w-44)
	} else {
		for i, src := range sources {
			ry := curY + 56 + float32(i)*64
			if i > 0 {
				rule60(c, &t, x+22, ry, w-44)
			}
			id, _ := src["id"].(string)
			name, _ := src["name"].(string)
			kind, _ := src["kind"].(string)
			rawURL, _ := src["url"].(string)
			hasCred := src["hasCredential"] == true

			kindLabel := "ICS"
			if kind == "caldav" {
				kindLabel = "CalDAV"
			}
			meta := kindLabel + " · " + maskCalendarURL(rawURL)
			if hasCred {
				meta += " · DPAPI"
			}
			if st, ok := statusByID[id]; ok {
				if errStr, _ := st["error"].(string); errStr != "" {
					meta += " · 失败：" + errStr
				} else if st["ok"] == true {
					cnt := calendarIntField(st, "eventCount", 0)
					meta += fmt.Sprintf(" · %d 条日程", cnt)
				}
			}
			heading60(c, name, x+22, ry+12, 14, t.text, w-150)
			label60(c, meta, x+22, ry+36, 12, t.secondary, 400, w-150)
			srcID := id
			Button60(c, &t, "移除日历源-"+srcID, x+w-88, ry+16, 66, 30, "移除", "", 1, true, func() {
				a.sendCalendarCommand("calendarSourceRemove", map[string]any{"id": srcID})
			})
		}
	}
	curY += listH + 16

	// 5. 同步状态与即将到来日程预览卡
	upH := float32(104)
	if len(upcoming) > 0 {
		upH = 56 + float32(len(upcoming))*54 + 12
	}
	card60(c, &t, x, curY, w, upH, 16)
	heading60(c, "同步状态与日程预览", x+22, curY+18, 15, t.text, 240)
	if lastErr != "" {
		label60(c, "最近同步错误："+lastErr, x+220, curY+21, 12, t.red, 500, w-242)
	}
	if len(upcoming) == 0 {
		label60(c, "当前无即将开始或正在进行的日程，灵动岛不显示倒计时卡片。", x+22, curY+56, 12.5, t.secondary, 400, w-44)
	} else {
		for i, ev := range upcoming {
			ry := curY + 56 + float32(i)*54
			if i > 0 {
				rule60(c, &t, x+22, ry, w-44)
			}
			summary, _ := ev["summary"].(string)
			timeRange, _ := ev["timeRange"].(string)
			loc, _ := ev["location"].(string)
			cd, _ := ev["countdown"].(string)
			sub := timeRange
			if loc != "" {
				if sub != "" {
					sub += " · "
				}
				sub += loc
			}
			heading60(c, summary, x+22, ry+8, 13.5, t.text, w-150)
			label60(c, sub, x+22, ry+30, 12, t.secondary, 400, w-150)
			cdColor := t.blue
			if ev["ongoing"] == true {
				cdColor = t.green
			}
			label60(c, cd, x+w-118, ry+18, 12.5, cdColor, 600, 96)
		}
	}
	return curY + upH
}
