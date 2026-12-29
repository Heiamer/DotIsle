package ui

import (
	"testing"

	"dotisle/settings/i18n"
)

func TestAppLanguageHotSwitch(t *testing.T) {
	defer i18n.SetActiveLocale(i18n.LocaleZhCN)

	var pushedKey string
	var pushedVal any
	a := &App{
		Connected: true,
		State: map[string]any{
			"settings": map[string]any{
				"Language": "zh-CN",
			},
		},
		onCommand: func(cmd string, raw any) {
			if cmd == "update" {
				if payload, ok := raw.(map[string]any); ok {
					pushedKey, _ = payload["key"].(string)
					pushedVal = payload["value"]
				}
			}
		},
	}

	if got := a.syncLocale(); got != i18n.LocaleZhCN {
		t.Fatalf("initial syncLocale = %q, want zh-CN", got)
	}
	if got := tr(i18n.KeyCommonLangLabel); got != "界面语言" {
		t.Fatalf("zh-CN label = %q, want 界面语言", got)
	}

	a.setLanguage("en-US")
	if got := a.locale(); got != i18n.LocaleEnUS {
		t.Fatalf("after setLanguage(en-US): locale = %q, want en-US", got)
	}
	if pushedKey != "Language" || pushedVal != "en-US" {
		t.Fatalf("expected IPC update Language=en-US, got %q=%v", pushedKey, pushedVal)
	}
	if got := tr(i18n.KeyCommonLangLabel); got != "Interface Language" {
		t.Fatalf("en-US label = %q, want Interface Language", got)
	}

	// 非法语言值归一化至 zh-CN
	a.setLanguage("invalid-xx")
	if got := a.locale(); got != i18n.LocaleZhCN {
		t.Fatalf("invalid locale should normalize to zh-CN, got %q", got)
	}
	if got := tr(i18n.KeyCommonLangLabel); got != "界面语言" {
		t.Fatalf("reset zh-CN label = %q, want 界面语言", got)
	}
}
