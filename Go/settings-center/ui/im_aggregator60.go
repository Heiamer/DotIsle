package ui

import (
	"dotisle/settings/i18n"
	"fmt"

	s "github.com/egoist/mygo/style"
)

type goImConversation struct {
	ID           string
	Platform     string
	PlatformName string
	Sender       string
	Body         string
	BodySource   string
	UiaStatus    string
	UiaReason    string
	UnreadCount  int
	CanFocus     bool
}

type goImPlatformItem struct {
	Key   string
	Label string
}

// 完整覆盖 7 大桌面 IM 平台（含企业微信）。
var imAggregatorPlatforms = []goImPlatformItem{
	{Key: "wechat", Label: tr(i18n.KeyUiImAggregator6068406df3)},
	{Key: "qq", Label: "QQ"},
	{Key: "discord", Label: "Discord"},
	{Key: "telegram", Label: "Telegram"},
	{Key: "dingtalk", Label: tr(i18n.KeyUiImAggregator6032f35a70)},
	{Key: "feishu", Label: tr(i18n.KeyUiImAggregator60A05c05ae)},
	{Key: "wecom", Label: tr(i18n.KeyUiImAggregator60C1983c6d)},
}

func (a *App) imAggregatorState() (map[string]any, map[string]any, []goImConversation) {
	var stateMap map[string]any
	if a.State != nil {
		stateMap, _ = a.State["imMessages"].(map[string]any)
	}
	var cfgMap map[string]any
	if stateMap != nil {
		cfgMap, _ = stateMap["settings"].(map[string]any)
	}
	if cfgMap == nil {
		if raw, ok := a.settings()["ImAggregator"].(map[string]any); ok {
			cfgMap = raw
		}
	}
	if cfgMap == nil {
		cfgMap = map[string]any{
			"enabled":     true,
			"uiaReadBody": true,
			"wechat":      false,
			"qq":          true,
			"discord":     true,
			"telegram":    true,
			"dingtalk":    true,
			"feishu":      true,
			"wecom":       true,
		}
	}

	var convs []goImConversation
	if stateMap != nil {
		if rawList, ok := stateMap["conversations"].([]any); ok {
			for _, entry := range rawList {
				m, ok := entry.(map[string]any)
				if !ok {
					continue
				}
				unread := 0
				if f, ok := m["unreadCount"].(float64); ok {
					unread = int(f)
				}
				canFocus, _ := m["canFocus"].(bool)
				convs = append(convs, goImConversation{
					ID:           stateString(m, "", "id"),
					Platform:     stateString(m, "", "platform"),
					PlatformName: stateString(m, "", "platformName"),
					Sender:       stateString(m, "", "sender"),
					Body:         stateString(m, "", "body"),
					BodySource:   stateString(m, "none", "bodySource"),
					UiaStatus:    stateString(m, "uia_disabled", "uiaStatus"),
					UiaReason:    stateString(m, "", "uiaReason"),
					UnreadCount:  unread,
					CanFocus:     canFocus,
				})
			}
		}
	}
	return stateMap, cfgMap, convs
}

func imBoolSetting(cfg map[string]any, key string, fallback bool) bool {
	if cfg == nil {
		return fallback
	}
	if v, ok := cfg[key].(bool); ok {
		return v
	}
	return fallback
}

func (a *App) imAggregatorCardHeight() float32 {
	_, _, convs := a.imAggregatorState()
	shown := len(convs)
	hasOverflow := shown > 4
	if shown > 4 {
		shown = 4
	}
	// 2 行 7 平台胶囊区 + 标题/UIA 开关区
	base := float32(256)
	if shown == 0 {
		return base + 42
	}
	extra := float32(12)
	if hasOverflow {
		extra += 36
	}
	return base + float32(shown)*56 + extra
}

// imAggregatorCard60 在 COUI 17 风格控制中心中渲染 IM 消息聚合与 Windows UIA 正文读取卡片。
func (a *App) imAggregatorCard60(t *tokens60, x, y, w float32) float32 {
	stateMap, cfgMap, convs := a.imAggregatorState()
	enabled := imBoolSetting(cfgMap, "enabled", true)
	uiaReadBody := imBoolSetting(cfgMap, "uiaReadBody", true)
	uiaReason := stateString(stateMap, "", "uiaReason")
	if !uiaReadBody {
		uiaReason = tr(i18n.KeyUiImAggregator60Cac936cf)
	} else if uiaReason == "" || uiaReason == tr(i18n.KeyUiImAggregator60Cac936cf) {
		uiaReason = tr(i18n.KeyUiImAggregator602ac3d40a)
	}

	cardH := a.imAggregatorCardHeight()
	card60(t, x, y, w, cardH, 14)

	heading60(tr(i18n.KeyUiCoui20F736fe5d), x+20, y+16, 15, t.text, w-200)
	label60(tr(i18n.KeyUiImAggregator60E117a914), x+20, y+38, 12, t.secondary, 400, w-200).Style(s.Overflow(s.Clip))

	// TODO(mygo 1.0): c.Key is gone: give an element its key with .Key(k), and keyed rows with ui.For
	Button60(t, tr(i18n.KeyUiImAggregator601476054f), x+w-148, y+16, 76, 30, tr(i18n.KeyUiExtensions2038108eaa), "restart_alt", 1, true, func() {
		a.command("imRefresh", nil)
	}).Label(tr(i18n.KeyUiImAggregator601476054f)).Style(s.Radius(15))
	toggle60(t, x+w-60, y+19, enabled, func() {
		a.command("imConfigure", map[string]any{"enabled": !enabled})
	}).Label(tr(i18n.KeyUiImAggregator60676b9f58))

	rule60(t, x+20, y+64, w-40)

	// Windows UIA 实时正文读取开关
	label60(tr(i18n.KeyUiImAggregator60A130749e), x+20, y+76, 13, t.text, 600, w-100)
	label60(uiaReason, x+20, y+96, 12, t.secondary, 400, w-100).Style(s.Overflow(s.Clip))
	toggle60(t, x+w-60, y+82, uiaReadBody, func() {
		a.command("imConfigure", map[string]any{"uiaReadBody": !uiaReadBody})
	}).Label(tr(i18n.KeyUiImAggregator6046591042))

	rule60(t, x+20, y+122, w-40)

	// 7 平台自适应两行流式开关（兼容 520dp 窄宽容器）
	label60(tr(i18n.KeyUiImAggregator6082405d83), x+20, y+132, 12, t.secondary, 500, w-40).Style(s.Overflow(s.Clip))
	const gap = float32(8)
	const colsPerRow = 4
	btnW := (w - 40 - float32(colsPerRow-1)*gap) / float32(colsPerRow)
	if btnW < 72 {
		btnW = 72
	}
	for i, plat := range imAggregatorPlatforms {
		defaultOn := plat.Key != "wechat"
		on := imBoolSetting(cfgMap, plat.Key, defaultOn)
		row := i / colsPerRow
		col := i % colsPerRow
		bx := x + 20 + float32(col)*(btnW+gap)
		by := y + 154 + float32(row)*38
		kind := 1
		if on && enabled {
			kind = 0
		}
		key := plat.Key
		lbl := plat.Label
		curOn := on
		Button60(t, tr(i18n.KeyUiImAggregator6098bebd4b)+lbl, bx, by, btnW, 30, lbl, "", kind, enabled, func() {
			// 合规门禁：开启微信平台时必须走 10 秒风控风险确认弹窗，严禁绕过
			if key == "wechat" {
				if !curOn {
					a.openWechatWarning()
					return
				}
				a.command("imConfigure", map[string]any{"wechat": false})
				a.pushNative(wechatHintsKey, false)
				return
			}
			a.command("imConfigure", map[string]any{key: !curOn})
		}).Label(tr(i18n.KeyUiImAggregator6098bebd4b) + lbl).Style(s.Radius(15))
	}

	rule60(t, x+20, y+234, w-40)

	// 实时聚合未读会话列表
	rowY := y + 244
	if len(convs) == 0 {
		label60(tr(i18n.KeyUiImAggregator609cb38712), x+20, rowY+6, 12, t.secondary, 400, w-40).Style(s.Overflow(s.Clip))
		return cardH
	}

	shown := len(convs)
	if shown > 4 {
		shown = 4
	}
	for i := 0; i < shown; i++ {
		conv := convs[i]
		title := fmt.Sprintf("%s · %s", conv.PlatformName, conv.Sender)
		if conv.UnreadCount > 0 {
			title = fmt.Sprintf(tr(i18n.KeyUiImAggregator6096ef9f94), title, conv.UnreadCount)
		}
		subtitle := conv.Body
		if subtitle == "" {
			if conv.UiaReason != "" {
				subtitle = tr(i18n.KeyUiImAggregator60C04ae1f0) + conv.UiaReason + "）"
			} else {
				subtitle = tr(i18n.KeyUiImAggregator60A69a55fa)
			}
		}
		label60(title, x+20, rowY+2, 13, t.text, 600, w-220).Style(s.Overflow(s.Clip))
		label60(subtitle, x+20, rowY+23, 12, t.secondary, 400, w-220).Style(s.Overflow(s.Clip))

		convID := conv.ID
		convPlat := conv.Platform
		Button60(t, tr(i18n.KeyUiImAggregator607c44419f)+convID, x+w-190, rowY+8, 102, 30, tr(i18n.KeyUiImAggregator605d4cde26), "arrow_forward", 0, conv.CanFocus, func() {
			a.command("imFocus", map[string]any{"id": convID, "platform": convPlat})
		}).Label(tr(i18n.KeyUiImAggregator607c44419f) + convID).Style(s.Radius(15))
		Button60(t, tr(i18n.KeyUiImAggregator60A66f2853)+convID, x+w-80, rowY+8, 60, 30, tr(i18n.KeyUiExtensions20642ec8b5), "", 1, true, func() {
			a.command("imDismiss", map[string]any{"id": convID})
		}).Label(tr(i18n.KeyUiImAggregator60A66f2853) + convID).Style(s.Radius(15))

		rowY += 56
	}

	if len(convs) > shown {
		label60(fmt.Sprintf(tr(i18n.KeyUiImAggregator608f15f396), len(convs), shown), x+20, rowY+6, 12, t.secondary, 400, w-140).Style(s.Overflow(s.Clip))
		Button60(t, tr(i18n.KeyUiImAggregator605645f09d), x+w-116, rowY, 96, 28, tr(i18n.KeyUiImAggregator60Ac210d6e), "", 1, true, func() {
			a.command("imDismiss", map[string]any{"all": true})
		}).Label(tr(i18n.KeyUiImAggregator605645f09d)).Style(s.Radius(14))
	}
	return cardH
}
