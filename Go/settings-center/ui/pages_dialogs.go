// The QuickReminder (一句话快速提醒) and app Rule (新建/编辑应用提醒) dialogs,
// ported from the DialogKind::QuickReminder and DialogKind::Rule branches of
// views.rs fn dialog. The payloads follow model.rs (quickReminderPreview /
// quickReminderCommit / appRuleSave / appRuleAction) and the reply handling
// follows native_sync.rs apply_native_reply: success closes the dialog, the
// host message lands in the dialog error line.
//
// Visibility contract (dialogs_hook.go dialogViews): the caller sets
// a.showQuickReminder / a.showRuleDialog + a.ruleEditID and calls these
// builders only while the flag is up; this file clears the flag when the
// dialog closes (Esc, backdrop click or 取消).
package ui

import (
	"fmt"
	"strconv"
	"strings"

	"dotisle/settings/island"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// dialogUI holds the two dialog drafts (the same pattern as focusDialog /
// todoDialogDraft). The shown shadows detect the open transition so every
// open prefills fresh, like the Rust Action::QuickReminder / Action::EditRule.
var dialogUI struct {
	quickShown  bool   // the dialog was rendered since the flag went up
	quickText   string // the one field, 300 runes (model.rs Field::new)
	quickSent   string // text the last quickReminderPreview was sent for
	quickSeq    uint64 // bumped per request; stale replies are dropped
	quickToken  string // previewToken of the latest successful parse
	quickDate   string
	quickTime   string
	quickTitle  string
	quickErr    string
	quickScroll *ui.ScrollState

	ruleShown    bool   // the dialog was rendered since the flag went up
	ruleInitID   string // editID the draft was last prefilled for
	ruleName     string
	rulePath     string
	ruleMsg      string
	ruleCool     string
	ruleThresh   string
	ruleDaily    bool // trigger chip: foregroundDaily vs enter
	ruleEnabled  bool
	ruleErr      string
	ruleRevision any // the edited rule's revision for appRuleAction
	ruleScroll   *ui.ScrollState
}

// openQuickReminder is Action::QuickReminder (model.rs): raise the flag; the
// field resets on the first rendered frame.
func (a *App) openQuickReminder() {
	a.showQuickReminder = true
}

// prefillRuleDraft is the Action::EditRule field setup (model.rs): the five
// fields and the trigger chip read from the appRules item, falling back to the
// Rust defaults (cooldown 30, threshold 60, trigger enter) when missing.
func (a *App) prefillRuleDraft(id string) {
	var rule map[string]any
	if items, ok := a.State["appRules"].([]any); ok {
		for _, v := range items {
			item, _ := v.(map[string]any)
			if item != nil && leafStr(item["id"], "") == id {
				rule = item
				break
			}
		}
	}
	dialogUI.ruleName = ""
	dialogUI.rulePath = ""
	dialogUI.ruleMsg = ""
	dialogUI.ruleCool = "30"
	dialogUI.ruleThresh = "60"
	dialogUI.ruleDaily = false
	dialogUI.ruleEnabled = true
	dialogUI.ruleRevision = nil
	if rule == nil {
		return
	}
	dialogUI.ruleName = leafStr(rule["name"], "")
	dialogUI.rulePath = leafStr(rule["executablePath"], "")
	dialogUI.ruleMsg = leafStr(rule["message"], "")
	if v, ok := rule["cooldownMinutes"].(float64); ok {
		dialogUI.ruleCool = strconv.Itoa(int(v))
	}
	if v, ok := rule["thresholdMinutes"].(float64); ok {
		dialogUI.ruleThresh = strconv.Itoa(int(v))
	}
	dialogUI.ruleDaily = leafStr(rule["trigger"], "") == "foregroundDaily"
	dialogUI.ruleEnabled = rule["enabled"] != false
	dialogUI.ruleRevision = rule["revision"]
}

// parseRuleMinutes mirrors Rust d.fields[i].value.parse::<u32>().unwrap_or(0).
func parseRuleMinutes(s string) uint32 {
	if v, err := strconv.ParseUint(strings.TrimPrefix(s, "+"), 10, 32); err == nil {
		return uint32(v)
	}
	return 0
}

// quickReminderDialog renders views.rs dialog for DialogKind::QuickReminder:
// the 560x380 card with one field at y+88, the format hint at y+166, the parse
// line at y+206 and the 确认创建提醒 button at y+250, error at h-104, cancel
// and 解析时间 at h-70. The parse (quickReminderPreview) re-sends whenever the
// text changes so the preview follows typing; 解析时间 sends it again like
// Action::SaveModal does.
func (a *App) quickReminderDialog(w, h float32) {
	// First frame after the flag went up: Action::QuickReminder opens with a
	// fresh field and no parse result.
	if !dialogUI.quickShown {
		dialogUI.quickShown = true
		dialogUI.quickText = ""
		dialogUI.quickSent = ""
		dialogUI.quickToken = ""
		dialogUI.quickDate = ""
		dialogUI.quickTime = ""
		dialogUI.quickTitle = ""
		dialogUI.quickErr = ""
		dialogUI.quickScroll = ui.NewScrollState()
		dialogUI.quickSeq++
	}
	// A text change clears the parse and the error like Model::input, then
	// requests a fresh quickReminderPreview for the new text.
	if dialogUI.quickText != dialogUI.quickSent {
		dialogUI.quickSent = dialogUI.quickText
		dialogUI.quickToken = ""
		dialogUI.quickErr = ""
		a.sendQuickPreview()
	}
	p := &a.Palette
	t := theme60(p)
	dw := min(float32(520), max(float32(300), w-32))
	dh := min(float32(364), max(float32(260), h-32))
	open := true
	dismissQuick := func() {
		a.showQuickReminder = false
		dialogUI.quickShown = false
		a.requestRebuild()
	}
	dialogBaseCompat(&open, dismissQuick, func(backdrop, panel ui.Element) {
		backdrop.Style(style.Background(AlphaCol(0, 0.40)))
		panel.Style(style.Width(dw)).Style(style.Height(dh))
		modalSurface60(&panel, &t)
		panel.Children(func() {
			iconTile60(&t, "bolt", 22, 18, 34, t.blue)
			heading60("一句话快速提醒", 66, 17, 17, t.text, dw-126)
			label60("自然语言输入，自动识别日期、时间与事项", 66, 39, 12, t.secondary, 400, dw-126)
			shellIconButton60(&t, "quick-rem-close", "取消", "close", dw-50, 16, 32, dismissQuick)
			rule60(&t, 0, 66, dw)

			const headerH float32 = 72
			const footerH float32 = 88
			bodyH := max(float32(80), dh-headerH-footerH)
			innerH := float32(116)
			if dialogUI.quickToken != "" {
				innerH = 204
			}
			if dialogUI.quickScroll == nil {
				dialogUI.quickScroll = ui.NewScrollState()
			}
			scroller := ui.ScrollView().Key("quick-reminder-scroll").TrackScroll(dialogUI.quickScroll).Style(
				style.Position(style.Absolute), style.Left(0), style.Top(headerH), style.Width(dw), style.Height(bodyH),
			)
			scroller.Children(func() {
				ui.Box().Style(style.Width(dw), style.Height(max(bodyH, innerH))).Children(func() {
					a.dialogField(p, 24, 10, dw-48, "例如：20分钟后取快递", &dialogUI.quickText, 300)
					label60("支持几分钟后、今天 / 明天 HH:MM，以及具体日期。", 24, 82, 12, t.muted, 400, dw-48)
					if dialogUI.quickToken != "" {
						ui.Box().Style(
							style.Position(style.Absolute), style.Left(24), style.Top(112), style.Width(dw-48), style.Height(78),
							style.Radius(12), style.Background(activeFill60(&t)), style.BorderWidth(1), style.BorderColor(AlphaCol(t.blue, 0.28)),
						).Children(func() {
							label60("已识别提醒", 14, 10, 11.5, t.blue, 600, 90).IgnoreInput(true)
							heading60(fmt.Sprintf("%s %s · %s", dialogUI.quickDate, dialogUI.quickTime, dialogUI.quickTitle), 14, 30, 15, t.text, dw-48-156)
							Button60(&t, "确认创建提醒", dw-48-136, 22, 122, 34, "确认创建提醒", "check", ButtonKindPrimary, true, a.sendQuickCommit).Label("确认创建提醒")
						})
					}
				})
			})
			if dialogUI.quickErr != "" {
				label60(dialogUI.quickErr, 24, dh-84, 12, t.red, 500, dw-48)
			}
			rule60(&t, 0, dh-60, dw)
			cancelW := min(float32(84), (dw-60)/2)
			parseW := min(float32(104), dw-48-cancelW-10)
			Button60(&t, "取消快速提醒", dw-24-parseW-10-cancelW, dh-46, cancelW, 34, "取消", "", ButtonKindSecondary, true, dismissQuick).Label("取消快速提醒")
			Button60(&t, "解析时间", dw-24-parseW, dh-46, parseW, 34, "解析时间", "", ButtonKindPrimary, true, a.sendQuickPreview).Label("解析时间")
		})
	})
	if !open {
		a.showQuickReminder = false
		dialogUI.quickShown = false
	}
}

// sendQuickPreview is Action::SaveModal DialogKind::QuickReminder (model.rs):
// quickReminderPreview {"text": ...}. The latest request wins; success shows
// the date/time/title line, failure the host message (native_sync.rs).
func (a *App) sendQuickPreview() {
	text := dialogUI.quickText
	dialogUI.quickSeq++
	seq := dialogUI.quickSeq
	a.startAsync(func() {
		reply, err := island.Request("quickReminderPreview", map[string]any{"text": text})
		a.applyAsync(func() {
			if !a.showQuickReminder || seq != dialogUI.quickSeq {
				a.Refresh()
				return
			}
			dialogUI.quickToken = ""
			switch {
			case err != nil:
				dialogUI.quickErr = localizeIPCError(err)
			case reply["success"] == true:
				dialogUI.quickToken, _ = reply["previewToken"].(string)
				dialogUI.quickDate, _ = reply["date"].(string)
				dialogUI.quickTime, _ = reply["time"].(string)
				dialogUI.quickTitle, _ = reply["title"].(string)
				dialogUI.quickErr = ""
			default:
				dialogUI.quickErr = leafStr(reply["message"], "操作失败")
			}
			a.Refresh()
		})
	})
}

// sendQuickCommit is Action::QuickCommit (model.rs): quickReminderCommit with
// the previewToken and the "vello-" clientRequestId; success closes the dialog
// and raises the 提醒已创建 toast (native_sync.rs apply_native_reply).
func (a *App) sendQuickCommit() {
	token := dialogUI.quickToken
	if token == "" {
		return
	}
	a.startAsync(func() {
		reply, err := island.Request("quickReminderCommit", map[string]any{
			"previewToken":    token,
			"clientRequestId": "vello-" + token,
		})
		a.applyAsync(func() {
			switch {
			case err != nil:
				dialogUI.quickErr = localizeIPCError(err)
			case reply["success"] == false:
				dialogUI.quickErr = leafStr(reply["message"], "操作失败")
			default:
				a.showQuickReminder = false
				dialogUI.quickShown = false
				dialogUI.quickToken = ""
				dialogUI.quickErr = ""
				a.pushToast("提醒已创建")
			}
			a.Refresh()
		})
	})
}

// ruleDialog renders views.rs dialog for DialogKind::Rule: the 560x620 card
// with five fields on the 74px pitch, the trigger chip at y+470, the current
// mode line at y+480, error at h-104 and the cancel/save pair at h-70. editID
// is the rule being edited ("" = new rule); the draft prefills on every open
// and whenever the edit target changes.
func (a *App) ruleDialog(w, h float32, editID string) {
	// First frame after the flag went up (Action::EditRule) or a new edit
	// target: prefill the five fields from the appRules item.
	if !dialogUI.ruleShown || dialogUI.ruleInitID != editID {
		dialogUI.ruleShown = true
		dialogUI.ruleInitID = editID
		dialogUI.ruleErr = ""
		dialogUI.ruleScroll = ui.NewScrollState()
		a.prefillRuleDraft(editID)
	}
	p := &a.Palette
	t := theme60(p)
	dw := min(float32(540), max(float32(320), w-32))
	dh := min(float32(592), max(float32(320), h-32))
	open := true
	dismissRule := func() {
		a.showRuleDialog = false
		dialogUI.ruleShown = false
		a.requestRebuild()
	}
	dialogBaseCompat(&open, dismissRule, func(backdrop, panel ui.Element) {
		backdrop.Style(style.Background(AlphaCol(0, 0.40)))
		panel.Style(style.Width(dw)).Style(style.Height(dh))
		modalSurface60(&panel, &t)
		panel.Children(func() {
			title := "新建应用提醒"
			if editID != "" {
				title = "编辑应用提醒"
			}
			iconTile60(&t, "bell", 22, 16, 34, t.blue)
			heading60(title, 66, 15, 17, t.text, dw-126)
			label60("在进入指定应用或达到当日使用时长时在灵动岛提醒", 66, 37, 12, t.secondary, 400, dw-126)
			shellIconButton60(&t, "rule-close", "取消", "close", dw-50, 16, 32, dismissRule)
			rule60(&t, 0, 64, dw)

			const headerH float32 = 68
			const footerH float32 = 84
			bodyH := max(float32(120), dh-headerH-footerH)
			innerH := float32(428)
			if dialogUI.ruleScroll == nil {
				dialogUI.ruleScroll = ui.NewScrollState()
			}
			scroller := ui.ScrollView().Key("rule-dialog-scroll").TrackScroll(dialogUI.ruleScroll).Style(
				style.Position(style.Absolute), style.Left(0), style.Top(headerH), style.Width(dw), style.Height(bodyH),
			)
			scroller.Children(func() {
				ui.Box().Style(style.Width(dw), style.Height(max(bodyH, innerH))).Children(func() {
					labels := [5]string{
						"规则名称",
						"程序完整路径 · .exe",
						"提醒内容",
						"进入提醒冷却 · 5 / 15 / 30 / 60 分钟",
						"前台累计阈值 · 10–240 分钟",
					}
					values := [5]*string{&dialogUI.ruleName, &dialogUI.rulePath,
						&dialogUI.ruleMsg, &dialogUI.ruleCool, &dialogUI.ruleThresh}
					maxs := [5]int{60, 260, 200, 3, 3}
					for i := 0; i < 5; i++ {
						a.dialogField(p, 24, 10+float32(i)*70, dw-48, labels[i], values[i], maxs[i])
					}
					segY := float32(368)
					label60("触发方式", 24, segY+7, 13, t.text, 500, 80)
					segW := min(float32(340), dw-48-84)
					segmented60(&t, []string{"进入应用时提醒", "按前台累计时长触发"}, dw-24-segW, segY, segW, 34, boolInt(dialogUI.ruleDaily), func(i int) {
						dialogUI.ruleDaily = i == 1
					})
				})
			})
			if dialogUI.ruleErr != "" {
				label60(dialogUI.ruleErr, 24, dh-80, 12, t.red, 500, dw-48)
			}
			rule60(&t, 0, dh-58, dw)
			saveW, cancelW, delW := float32(96), float32(84), float32(84)
			if editID != "" {
				Button60(&t, "删除应用提醒", 24, dh-45, delW, 34, "删除", "delete", ButtonKindSecondary, true, a.sendRuleDelete).Label("删除应用提醒")
			}
			Button60(&t, "取消应用提醒", dw-24-saveW-10-cancelW, dh-45, cancelW, 34, "取消", "", ButtonKindSecondary, true, dismissRule).Label("取消应用提醒")
			Button60(&t, "保存应用提醒", dw-24-saveW, dh-45, saveW, 34, "保存", "", ButtonKindPrimary, true, a.sendRuleSave).Label("保存应用提醒")
		})
	})
	if !open {
		a.showRuleDialog = false
		dialogUI.ruleShown = false
	}
}

// sendRuleSave is Action::SaveModal DialogKind::Rule (model.rs): the appRuleSave
// payload with the u32 parses (unwrap_or 0) and the chip-driven trigger.
// Success closes the dialog; failure shows the host message in the dialog.
func (a *App) sendRuleSave() {
	payload := a.ruleSavePayload()
	a.startAsync(func() {
		reply, err := island.Request("appRuleSave", payload)
		a.applyAsync(func() {
			switch {
			case err != nil:
				dialogUI.ruleErr = localizeIPCError(err)
			case reply["success"] == false:
				dialogUI.ruleErr = leafStr(reply["message"], "操作失败")
			default:
				// native_sync.rs: appRuleSave success closes the dialog without
				// a toast; the refreshed rules list comes with the snapshot.
				a.showRuleDialog = false
				dialogUI.ruleShown = false
			}
			a.Refresh()
		})
	})
}

func (a *App) ruleSavePayload() map[string]any {
	trigger := "enter"
	if dialogUI.ruleDaily {
		trigger = "foregroundDaily"
	}
	return map[string]any{
		"id":               a.ruleEditID,
		"name":             dialogUI.ruleName,
		"executablePath":   dialogUI.rulePath,
		"message":          dialogUI.ruleMsg,
		"cooldownMinutes":  parseRuleMinutes(dialogUI.ruleCool),
		"thresholdMinutes": parseRuleMinutes(dialogUI.ruleThresh),
		"trigger":          trigger,
		"enabled":          dialogUI.ruleEnabled,
		"revision":         dialogUI.ruleRevision,
	}
}

// sendRuleDelete is the delete entry: appRuleAction {"id", "action": "delete",
// "revision"} as in preferences_ui.rs, with the revision guard of the host.
// Success closes the dialog because the rule is gone.
func (a *App) sendRuleDelete() {
	if a.ruleEditID == "" {
		return
	}
	payload := map[string]any{
		"id":       a.ruleEditID,
		"action":   "delete",
		"revision": dialogUI.ruleRevision,
	}
	a.startAsync(func() {
		reply, err := island.Request("appRuleAction", payload)
		a.applyAsync(func() {
			switch {
			case err != nil:
				dialogUI.ruleErr = localizeIPCError(err)
			case reply["success"] == false:
				dialogUI.ruleErr = leafStr(reply["message"], "操作失败")
			default:
				a.showRuleDialog = false
				dialogUI.ruleShown = false
			}
			a.Refresh()
		})
	})
}
