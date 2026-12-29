package ui

import (
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestIslandHotkeysContractMatchesCppHotkeyEngine(t *testing.T) {
	if len(islandHotkeyActions60) != 10 {
		t.Fatalf("expected 10 island hotkey actions, got %d", len(islandHotkeyActions60))
	}
	// 读取 C++ hotkey_engine.h 校验双端动作 ID 与默认值完全一致
	headerPath := filepath.Join("..", "..", "..", "Cpp", "island-core", "src", "hotkey_engine.h")
	raw, err := os.ReadFile(headerPath)
	if err != nil {
		t.Fatalf("read C++ hotkey_engine.h failed: %v", err)
	}
	re := regexp.MustCompile(`\{HotkeyAction::\w+,\s*\d+,\s*"([^"]+)",\s*"([^"]*)",\s*"([^"]+)"\}`)
	matches := re.FindAllStringSubmatch(string(raw), -1)
	if len(matches) != len(islandHotkeyActions60) {
		t.Fatalf("C++ kActionTable count (%d) != Go islandHotkeyActions60 count (%d)", len(matches), len(islandHotkeyActions60))
	}
	for i, m := range matches {
		goSpec := islandHotkeyActions60[i]
		cppID, cppDefault := m[1], m[2]
		if goSpec.ID != cppID {
			t.Fatalf("action[%d] ID mismatch: Go=%q C++=%q", i, goSpec.ID, cppID)
		}
		if goSpec.DefaultHotkey != cppDefault {
			t.Fatalf("action[%d] (%s) default mismatch: Go=%q C++=%q", i, goSpec.ID, goSpec.DefaultHotkey, cppDefault)
		}
	}
}

func TestNormalizeAndFormatCapturedHotkey(t *testing.T) {
	cases := []struct {
		raw  string
		want string
		err  bool
	}{
		{"", "", false},
		{"  ctrl + alt + f7 ", "Ctrl+Alt+F7", false},
		{"shift+ctrl+v", "Ctrl+Shift+V", false},
		{"alt+win+1", "Alt+Win+1", false},
		{"F7", "", true},
		{"Ctrl+", "", true},
		{"Ctrl+Alt+A+B", "", true},
	}
	for _, tc := range cases {
		got, errMsg := normalizeHotkeyString(tc.raw)
		if tc.err {
			if errMsg == "" {
				t.Errorf("normalizeHotkeyString(%q) expected error, got %q", tc.raw, got)
			}
			continue
		}
		if errMsg != "" || got != tc.want {
			t.Errorf("normalizeHotkeyString(%q) = (%q, %q), want (%q, \"\")", tc.raw, got, errMsg, tc.want)
		}
	}

	if _, cancel, clear, errMsg := formatCapturedHotkey(0, ui.KeyEscape); !cancel || clear || errMsg != "" {
		t.Fatalf("Escape should cancel recording: cancel=%v clear=%v err=%q", cancel, clear, errMsg)
	}
	if _, cancel, clear, errMsg := formatCapturedHotkey(0, ui.KeyBackspace); cancel || !clear || errMsg != "" {
		t.Fatalf("Backspace should clear binding: cancel=%v clear=%v err=%q", cancel, clear, errMsg)
	}
	if got, cancel, clear, errMsg := formatCapturedHotkey(ui.Ctrl|ui.Shift, ui.KeyV); got != "Ctrl+Shift+V" || cancel || clear || errMsg != "" {
		t.Fatalf("Ctrl+Shift+V capture failed: got=%q err=%q", got, errMsg)
	}
	if _, _, _, errMsg := formatCapturedHotkey(0, ui.KeyV); errMsg == "" {
		t.Fatalf("unmodified key must be rejected")
	}
}

func TestOnlineHotkeyUpdatesSendOnlyEditedAction(t *testing.T) {
	var commands []string
	var values []any
	app := &App{Connected: true, onCommand: func(name string, value any) {
		commands = append(commands, name)
		values = append(values, value)
	}}
	app.applyIslandHotkey("openClipboard", "Ctrl+Shift+V")
	app.applyIslandHotkey("toggleTier", "")
	app.resetIslandHotkeysToDefault()
	if strings.Join(commands, ",") != "hotkeyUpdate,hotkeyUpdate,hotkeyReset" {
		t.Fatalf("意外的快捷键命令序列 %v", commands)
	}
	want := []string{"Ctrl+Shift+V", ""}
	for i, id := range []string{"openClipboard", "toggleTier"} {
		payload := values[i].(map[string]any)
		if len(payload) != 2 || payload["action"] != id || payload["hotkey"] != want[i] {
			t.Fatalf("单项快捷键请求错误 %v", payload)
		}
	}
}

func TestIslandHotkeysApplyConflictClearResetAndSync(t *testing.T) {
	var pushedKey string
	var pushedVal map[string]any

	var app *App
	app = &App{
		Connected: false,
		State: map[string]any{
			"settings": map[string]any{
				"QuickReminderHotkey": "Ctrl+Alt+R",
				"IslandHotkeys": map[string]any{
					"toggleTier":        "Ctrl+Alt+F7",
					"toggleVisibility":  "Ctrl+Alt+F9",
					"cycleActivity":     "Ctrl+Alt+F10",
					"exitApp":           "Ctrl+Alt+F11",
					"openClipboard":     "",
					"openFileShelf":     "",
					"approveAiSession":  "",
					"rejectAiSession":   "",
					"toggleFocusTimer":  "",
					"joinActiveMeeting": "",
				},
			},
		},
		onCommand: func(name string, value any) {
			if name == "update" {
				if m, ok := value.(map[string]any); ok {
					pushedKey, _ = m["key"].(string)
					if vm, ok := m["value"].(map[string]any); ok {
						pushedVal = vm
						// 模拟离线写入后的设置快照
						app.State["settings"].(map[string]any)[pushedKey] = vm
					}
				}
			}
		},
	}

	// 1. 绑定剪贴板历史快捷键成功并同步 IslandHotkeys
	if !app.applyIslandHotkey("openClipboard", "ctrl+shift+v") {
		t.Fatalf("expected openClipboard bind to succeed, err=%q", app.hotkeys60.errorText)
	}
	if pushedKey != "IslandHotkeys" || pushedVal["openClipboard"] != "Ctrl+Shift+V" {
		t.Fatalf("unexpected pushed IslandHotkeys: key=%q val=%#v", pushedKey, pushedVal)
	}

	// 2. 与已有动作冲突被拦截并高亮
	if app.applyIslandHotkey("openFileShelf", "Ctrl+Shift+V") {
		t.Fatalf("expected conflict with openClipboard to be rejected")
	}
	if app.hotkeys60.conflictAction != "openClipboard" || app.hotkeys60.errorAction != "openFileShelf" || !strings.Contains(app.hotkeys60.errorText, "冲突") {
		t.Fatalf("unexpected conflict state: %+v", app.hotkeys60)
	}

	// 3. 与 QuickReminderHotkey 冲突也被拦截
	if app.applyIslandHotkey("openFileShelf", "Ctrl+Alt+R") {
		t.Fatalf("expected conflict with QuickReminderHotkey to be rejected")
	}
	if app.hotkeys60.conflictAction != "QuickReminderHotkey" {
		t.Fatalf("expected conflictAction=QuickReminderHotkey, got %q", app.hotkeys60.conflictAction)
	}

	// 4. 单项清空
	if !app.applyIslandHotkey("openClipboard", "") {
		t.Fatalf("expected clear openClipboard to succeed, err=%q", app.hotkeys60.errorText)
	}
	if app.islandHotkeyBindings()["openClipboard"] != "" {
		t.Fatalf("expected openClipboard to be empty after clear")
	}

	// 5. 修改默认项后一键恢复默认
	if !app.applyIslandHotkey("toggleTier", "Ctrl+Alt+T") {
		t.Fatalf("expected toggleTier rebind to succeed")
	}
	app.resetIslandHotkeysToDefault()
	got := app.islandHotkeyBindings()
	if got["toggleTier"] != "Ctrl+Alt+F7" || got["toggleVisibility"] != "Ctrl+Alt+F9" || got["exitApp"] != "Ctrl+Alt+F11" || got["openClipboard"] != "" {
		t.Fatalf("defaults not restored: %#v", got)
	}
}
