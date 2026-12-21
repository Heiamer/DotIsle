package ui

import (
	"fmt"

	"github.com/egoist/mygo/ui"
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

var imAggregatorPlatforms = []goImPlatformItem{
	{Key: "wechat", Label: "微信"},
	{Key: "qq", Label: "QQ"},
	{Key: "discord", Label: "Discord"},
	{Key: "telegram", Label: "Telegram"},
	{Key: "dingtalk", Label: "钉钉"},
	{Key: "feishu", Label: "飞书"},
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
			"uiaReadBody": false,
			"wechat":      true,
			"qq":          true,
			"discord":     true,
			"telegram":    true,
			"dingtalk":    true,
			"feishu":      true,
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
	if shown > 4 {
		shown = 4
	}
	base := float32(218)
	if shown == 0 {
		return base + 42
	}
	return base + float32(shown)*56 + 12
}

// imAggregatorCard60 renders the IM message aggregation & Windows UIA body reader card
// using existing 6.0 control center primitives (card60 / toggle60 / Button60).
func (a *App) imAggregatorCard60(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	stateMap, cfgMap, convs := a.imAggregatorState()
	enabled := imBoolSetting(cfgMap, "enabled", true)
	uiaReadBody := imBoolSetting(cfgMap, "uiaReadBody", false)
	uiaReason := stateString(stateMap, "UIA 正文读取已关闭", "uiaReason")
	if uiaReadBody && uiaReason == "" {
		uiaReason = "已启用 Windows UIA 实时正文读取（独立线程隔离）"
	}

	cardH := a.imAggregatorCardHeight()
	card60(c, t, x, y, w, cardH, 14)

	heading60(c, "IM 消息聚合", x+20, y+16, 15, t.text, w-200)
	label60(c, "聚合微信、QQ、Discord、Telegram、钉钉、飞书未读并支持一键跳回原窗口", x+20, y+38, 12, t.secondary, 400, w-200).Clip()

	Button60(c, t, "刷新 IM 聚合", x+w-148, y+16, 76, 30, "刷新", "refresh", 1, true, func() {
		a.command("imRefresh", nil)
	}).Radius(15)
	toggle60(c, t, x+w-60, y+19, enabled, func() {
		a.command("imConfigure", map[string]any{"enabled": !enabled})
	}).Label("IM 消息聚合总开关")

	rule60(c, t, x+20, y+64, w-40)

	// Windows UIA real-time message body reading switch
	label60(c, "Windows UIA 实时正文读取", x+20, y+76, 13, t.text, 600, w-100)
	label60(c, uiaReason, x+20, y+96, 12, t.secondary, 400, w-100).Clip()
	toggle60(c, t, x+w-60, y+82, uiaReadBody, func() {
		a.command("imConfigure", map[string]any{"uiaReadBody": !uiaReadBody})
	}).Label("UIA 实时正文读取开关")

	rule60(c, t, x+20, y+122, w-40)

	// 6-platform quick toggles
	label60(c, "启用平台", x+20, y+132, 12, t.secondary, 500, 96)
	const gap = float32(8)
	cols := len(imAggregatorPlatforms)
	btnW := (w - 40 - float32(cols-1)*gap) / float32(cols)
	if btnW < 64 {
		btnW = 64
	}
	for i, plat := range imAggregatorPlatforms {
		on := imBoolSetting(cfgMap, plat.Key, true)
		bx := x + 20 + float32(i)*(btnW+gap)
		kind := 1
		if on && enabled {
			kind = 0
		}
		key := plat.Key
		lbl := plat.Label
		Button60(c, t, "IM平台 "+lbl, bx, y+154, btnW, 30, lbl, "", kind, enabled, func() {
			a.command("imConfigure", map[string]any{key: !on})
		}).Radius(15)
	}

	rule60(c, t, x+20, y+196, w-40)

	// Live aggregated conversations
	rowY := y + 206
	if len(convs) == 0 {
		label60(c, "暂无未读 IM 聚合消息，收到新消息后可在此或灵动岛一键跳回原窗口。", x+20, rowY+6, 12, t.secondary, 400, w-40).Clip()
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
			title = fmt.Sprintf("%s（%d 条未读）", title, conv.UnreadCount)
		}
		subtitle := conv.Body
		if subtitle == "" {
			if conv.UiaReason != "" {
				subtitle = "未读取到正文（" + conv.UiaReason + "）"
			} else {
				subtitle = "未读取到正文"
			}
		}
		label60(c, title, x+20, rowY+2, 13, t.text, 600, w-220).Clip()
		label60(c, subtitle, x+20, rowY+23, 12, t.secondary, 400, w-220).Clip()

		convID := conv.ID
		convPlat := conv.Platform
		Button60(c, t, "跳回原窗口 "+convID, x+w-190, rowY+8, 102, 30, "跳回原窗口", "arrow_forward", 0, conv.CanFocus, func() {
			a.command("imFocus", map[string]any{"id": convID, "platform": convPlat})
		}).Radius(15)
		Button60(c, t, "标记已读 "+convID, x+w-80, rowY+8, 60, 30, "已读", "", 1, true, func() {
			a.command("imDismiss", map[string]any{"id": convID})
		}).Radius(15)

		rowY += 56
	}
	return cardH
}
