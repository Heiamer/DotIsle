package main

import (
	"bytes"
	"encoding/base64"
	"encoding/json"
	"fmt"
	"image/png"
	"math"
	"os"
	"os/exec"
	"path/filepath"
	"time"

	"dotisle/settings/island"
)

type object = map[string]any

func expect(ok bool, desc string) {
	if !ok {
		panic(desc)
	}
}

func call(command string, value any) object {
	reply, err := island.Request(command, value)
	if err != nil || reply["success"] != true {
		panic(fmt.Sprintf("%s: %v %v", command, reply, err))
	}
	return reply
}

func reject(command string, value any) {
	reply, err := island.Request(command, value)
	expect(err == nil && reply["success"] == false && reply["message"] != nil, "expected rejection: "+command)
}

func state() object { return call("state", nil) }

func first(result object, key string) object { return result[key].([]any)[0].(object) }

func checkLayout() {
	const key = "MusicCustomLayout"
	update := func(key string, value any) { call("update", object{"key": key, "value": value}) }
	update("Animation", false)
	wait("islandVisible", true)
	baseline := state()["settings"].(object)[key]
	draft := state()["settings"].(object)[key].(object)
	draft["enabled"] = true
	seen := map[string]bool{}
	for _, theme := range []string{"Reef", "Sand", "Mist", "InkIsle", "Tide", "Whitespace", "Halo", "Layered"} {
		draft["transportTheme"] = theme
		encoded := call("musicLayoutPreview", draft)["png"].(string)
		expect(!seen[encoded], "duplicate transport theme: "+theme)
		seen[encoded] = true
		if output := os.Getenv("DOTISLE_TEST_IMAGES"); output != "" {
			data, err := base64.StdEncoding.DecodeString(encoded)
			expect(err == nil && os.WriteFile(filepath.Join(output, theme+".png"), data, 0600) == nil, "save theme")
		}
	}
	update("TransportTheme", "Ripple")
	expect(state()["settings"].(object)[key].(object)["transportTheme"] == "Reef", "legacy transport alias")
	reject("update", object{"key": "TransportTheme", "value": "unknown"})
	update("TransportTheme", "Layered")
	update("Animation", true)
	draft["enabled"], draft["alignment"] = true, 1
	draft["elements"] = []object{{"element": 3, "x": 32, "y": 55, "width": 180}}
	modules := draft["modules"].([]any)
	for _, visible := range []bool{true, false} {
		modules[4].(object)["visible"] = visible
		result := call("musicLayoutPreview", draft)
		expect(result["width"] == float64(404) && result["height"] == float64(168) && result["padding"] == float64(20), "preview geometry")
		data, err := base64.StdEncoding.DecodeString(result["png"].(string))
		expect(err == nil, "layout base64")
		img, err := png.Decode(bytes.NewReader(data))
		expect(err == nil && math.Abs(float64(img.Bounds().Dx())/float64(img.Bounds().Dy())-444.0/208) < .01, "layout aspect")
		for _, x := range []int{10, 30, 414, 434} {
			_, _, _, alpha := img.At(img.Bounds().Dx()*x/444, img.Bounds().Dy()/2).RGBA()
			expect((alpha > 0x8000) == (x >= 20 && x < 424), "layout padding and horizontal alignment")
		}
		if output := os.Getenv("DOTISLE_TEST_IMAGES"); output != "" && visible {
			expect(os.WriteFile(filepath.Join(output, "layout.png"), data, 0600) == nil, "save layout")
		}
		boxes := map[int]object{}
		for _, item := range result["elements"].([]any) {
			box := item.(object)
			boxes[int(box["id"].(float64))] = box
		}
		expect(boxes[36] != nil && boxes[38] != nil && (boxes[6] != nil) == visible, "preview targets")
		expect(math.Abs(boxes[3]["x"].(float64)-32.32) < .01 && math.Abs(boxes[3]["w"].(float64)-181.8) < .01, "placement scaling")
	}
	expect(state()["settings"].(object)[key].(object)["enabled"] == false, "draft changed settings")
	call("update", object{"key": key, "value": draft})
	preview(2)
	hiddenDisplay := state()["settings"].(object)["HiddenDisplay"]
	update("HiddenDisplay", "None") // The default Strip keeps the renderer visible.
	call("toggleVisibility", nil)
	wait("islandVisible", false)
	expect(call("musicLayoutPreview", draft)["png"] != "", "hidden renderer preview")
	expect(state()["islandVisible"] == false, "preview restored hidden renderer")
	call("toggleVisibility", nil)
	wait("islandVisible", true)
	update("HiddenDisplay", hiddenDisplay)
	modules[1].(object)["kind"] = "header"
	reject("musicLayoutPreview", draft)
	modules[1].(object)["kind"] = "lyrics"
	draft["controls"] = []int{3, 5}
	reject("update", object{"key": key, "value": draft})
	call("update", object{"key": key, "value": baseline})
}

func checkSounds(wav string) {
	update := func(key string, value any) { call("update", object{"key": key, "value": value}) }
	settings := func() object { return state()["settings"].(object) }
	initial := settings()
	expect(initial["SoundLibraryVersion"] == float64(2) && initial["TodoSoundSource"] == "Custom" && initial["TodoSoundPath"] == wav, "legacy custom sound")
	expect(initial["NotificationSound"] == "Soft" && initial["DeviceSound"] == "Connect", "legacy built-in reset")
	for _, kind := range []string{"Soft", "Glass", "Bell", "Connect", "Bubble", "Bloom", "Ripple", "Breeze", "Wood", "Rise", "Drop", "Finish"} {
		expect(call("soundPreview", object{"kind": kind})["mutedForTest"] == true, "built-in preview not muted")
	}
	reject("soundPreview", object{"kind": "bad"})
	reject("soundSelect", object{"category": "Unknown", "kind": "Bloom"})
	reject("soundSelect", object{"category": "Notification", "source": "Custom"})
	for _, prefix := range []string{"Notification", "Device", "Todo"} {
		command := "soundPreview"
		if prefix == "Device" {
			command = "deviceSoundPreview"
		}
		for _, level := range []int{-1, 101} {
			reject("update", object{"key": prefix + "Volume", "value": level})
		}
		for _, path := range []string{`relative.wav`, `\\server\share\sound.wav`, `C:\NUL.wav`, `C:\bad.mp3`, wav + ".missing.wav"} {
			reject("update", object{"key": prefix + "SoundPath", "value": path})
		}
		update(prefix+"SoundEnabled", false)
		update(prefix+"SoundPath", wav)
		for _, level := range []int{0, 100, 23} {
			update(prefix+"Volume", level)
			expect(call(command, object{"todo": prefix == "Todo"})["mutedForTest"] == true, "custom preview")
		}
		call("soundSelect", object{"category": prefix, "source": "Builtin", "kind": "Wood"})
		call(command, object{"todo": prefix == "Todo", "kind": "Drop"})
		now := settings()
		expect(now[prefix+"Sound"] == "Wood" && now[prefix+"SoundSource"] == "Builtin" && now[prefix+"SoundPath"] == wav, "preview changed sound")
		call("soundSelect", object{"category": prefix, "source": "Custom"})
		if prefix != "Todo" {
			update(prefix+"SoundPath", "")
		}
	}
	call("resetBuiltinSounds", nil)
	now := settings()
	expect(now["TodoSound"] == "Wood" && now["TodoSoundSource"] == "Custom" && now["TodoVolume"] == float64(23), "lost custom sound")
	expect(now["DeviceSound"] == "Connect" && now["NotificationSound"] == "Soft" && now["NotificationSoundEnabled"] == false, "reset failed")
	update("TodoSoundEnabled", true)
	update("PauseNotifications", true)
	reject("soundPreview", nil)
	update("PauseNotifications", false)
}

func checkDevices() {
	expect(state()["deviceMonitoring"] == false, "demo registered hardware listeners")
	update := func(key string, value bool) { call("update", object{"key": key, "value": value}) }
	update("Animation", false)
	for _, key := range []string{"Headphone", "Speaker", "Gamepad", "Mouse", "Keyboard"} {
		update(key+"ConnectionRemindersEnabled", true)
	}
	seen := map[string]bool{}
	for _, kind := range []string{"headphones", "speaker", "gamepad", "mouse", "keyboard", "volume", "phone", "usb"} {
		call("devicePreview", object{"kind": kind, "connected": true})
		wait("deviceVisible", true)
		encoded := call("islandPreview", object{"mode": 2})["png"].(string)
		expect(!seen[encoded], "duplicate device preview: "+kind)
		seen[encoded] = true
		if output := os.Getenv("DOTISLE_TEST_IMAGES"); output != "" && kind == "headphones" {
			data, err := base64.StdEncoding.DecodeString(encoded)
			expect(err == nil && os.WriteFile(filepath.Join(output, "headphones.png"), data, 0600) == nil, "save device")
		}
	}
	update("PauseNotifications", true)
	wait("deviceVisible", false)
	reject("devicePreview", nil)
	update("PauseNotifications", false)
	update("DeviceRemindersEnabled", false)
	reject("devicePreview", nil)
	update("Animation", true)
}

func checkEditor() {
	update := func(key string, value any) { call("update", object{"key": key, "value": value}) }
	update("QuickReminderHotkey", " shift+Control+r ")
	expect(state()["quickHotkey"] == "Ctrl+Shift+R" && state()["quickHotkeyActive"] == false, "demo claimed hotkey")
	reject("update", object{"key": "QuickReminderHotkey", "value": "F7"})
	expect(state()["quickHotkey"] == "Ctrl+Shift+R", "invalid shortcut replaced previous binding")
	update("IslandExpandHotkey", " alt+control+e ")
	update("IslandToggleVisibleHotkey", " meta+shift+w ")
	update("IslandCycleHotkey", " ctrl+alt+F04 ")
	hotkeys := state()
	expect(hotkeys["islandExpandHotkey"] == "Ctrl+Alt+E" && hotkeys["islandExpandHotkeyActive"] == false, "expand hotkey normalization")
	expect(hotkeys["islandToggleVisibleHotkey"] == "Shift+Win+W" && hotkeys["islandToggleVisibleHotkeyActive"] == false, "toggle hotkey normalization")
	expect(hotkeys["islandCycleHotkey"] == "Ctrl+Alt+F4" && hotkeys["islandCycleHotkeyActive"] == false, "cycle hotkey normalization")
	reject("update", object{"key": "IslandExpandHotkey", "value": "ctrl+shift+r"})
	reject("update", object{"key": "IslandToggleVisibleHotkey", "value": "alt+ctrl+e"})
	reject("update", object{"key": "IslandCycleHotkey", "value": "F10"})
	hotkeys = state()
	expect(hotkeys["islandExpandHotkey"] == "Ctrl+Alt+E" && hotkeys["islandToggleVisibleHotkey"] == "Shift+Win+W" && hotkeys["islandCycleHotkey"] == "Ctrl+Alt+F4", "rejected shortcut overwrote existing island binding")
	update("IslandExpandHotkey", "")
	update("IslandToggleVisibleHotkey", "")
	update("IslandCycleHotkey", "")
	hotkeys = state()
	expect(hotkeys["islandExpandHotkey"] == "" && hotkeys["islandToggleVisibleHotkey"] == "" && hotkeys["islandCycleHotkey"] == "", "clearing island shortcuts failed")
	update("QuickReminderHotkey", "")
	update("SelectedSources", []string{" Netease ", "netease", "Spotify"})
	update("PlayerResponseMode", "Selected")
	update("LocalFolders", []string{`C:\Music`, `C:\music`})
	media := state()["settings"].(object)
	expect(media["SelectedSources"] == "Netease;Spotify" && len(media["LocalFolders"].([]any)) == 1, "Go player settings shape")
	reject("update", object{"key": "PlayerResponseMode", "value": "Some"})
	reject("update", object{"key": "SelectedSources", "value": []string{" "}})
	reject("update", object{"key": "LocalFolders", "value": []string{"relative"}})
	update("PlayerResponseMode", "All")
	update("Animation", false)
	update("AutoCompactWidth", false)
	for _, width := range []int{140, 337, 480} {
		update("CompactWidth", width)
		wait("compactWidth", math.Min(float64(width), 476))
		preview(0)
	}
	reject("update", object{"key": "AutoCompactMaxWidth", "value": 481})
	reject("update", object{"key": "CompactWidth", "value": 139})
	update("AutoCompactWidth", true)
	update("Animation", true)
	primary := first(state(), "displays")
	expect(primary["primary"] == true && primary["dpi"].(float64) > 0 && primary["id"] != "", "primary display")
	update("Display", primary["id"])
	update("Display", " disconnected ")
	expect(state()["settings"].(object)["Display"] == "disconnected", "display preference lost")
	update("Display", "")
	update("Floating", true)
	update("TopFraction", .5)
	reject("update", object{"key": "TopFraction", "value": 1.2})
	call("resetAppearance", nil)
	expect(state()["settings"].(object)["Floating"] == false, "appearance reset")
	update("IslandSizeMode", "Mini")
	update("VerificationCodeEnabled", false)
	update("MotionCurve", []float64{0.1, 0, 0.3, 1})
	update("IslandTopGap", 20)
	mini := state()
	expect(mini["compactHeight"] == float64(14) && mini["islandGeometry"].(object)["mini"] == true, "mini capsule")
	expect(len(mini["settings"].(object)["Motion"].(object)["Curve"].([]any)) == 4, "motion curve")
	reject("update", object{"key": "MotionCurve", "value": []float64{1, 0, 1, 2}})
	reject("update", object{"key": "IslandModuleOrder", "value": []string{"music", "music", "devices", "focus", "quota"}})
	reject("update", object{"key": "IslandSizeMode", "value": "unknown"})
	reject("islandPreview", object{"mode": 1})
	for _, gap := range []int{0, 20} {
		data, err := base64.StdEncoding.DecodeString(call("islandPreview", object{"gap": gap, "mini": true})["png"].(string))
		expect(err == nil, "mini base64")
		img, err := png.Decode(bytes.NewReader(data))
		expect(err == nil, "mini PNG")
		scale := float64(img.Bounds().Dy()) / 260
		for _, row := range []int{10, 21, 32} {
			_, _, _, alpha := img.At(img.Bounds().Dx()/2, int(float64(row+gap)*scale)).RGBA()
			expect((alpha > 0) == (row == 21), "mini gap or height wrong")
		}
	}
	update("MotionCurve", nil)
	update("IslandSizeMode", "Classic")
	update("IslandTopGap", 3)
	update("ProgressBarThumbEnabled", true)
	update("ProgressBarThumbSpin", true)
	bars := []string{"Normal", "Thin", "Thick", "Segmented", "Dots", "Gradient", "Wavy", "Rounded"}
	thumbs := []string{"Default", "Circle", "Square", "Pill", "Diamond", "Flower", "Heart", "Cookie", "Puffy", "Clover", "Clover8", "Gem", "Triangle", "Pentagon", "Cookie12", "Clam"}
	seen := map[string]bool{}
	for index, thumb := range thumbs {
		bar := bars[index%len(bars)]
		update("ProgressBarStyle", bar)
		update("ProgressBarThumb", thumb)
		result := call("playbackProgressPreview", object{"width": 361, "bar": bar, "thumb": thumb, "thumbOn": true, "spin": true, "glow": true})
		encoded := result["png"].(string)
		expect(!seen[encoded], "repeated progress style")
		seen[encoded] = true
		data, err := base64.StdEncoding.DecodeString(encoded)
		expect(err == nil, "progress base64")
		img, err := png.Decode(bytes.NewReader(data))
		expect(err == nil && img.Bounds().Dx() == 542 && img.Bounds().Dy() == 42, "progress dimensions")
		_, _, _, alpha := img.At(210, 21).RGBA()
		expect(alpha > 0, "missing progress thumb")
	}
	update("ProgressBarStyle", "Normal")
	update("ProgressBarThumbEnabled", false)
	reject("update", object{"key": "ProgressBarStyle", "value": "unknown"})
}

func preview(mode int) {
	reply := call("islandPreview", object{"mode": mode, "dual": true})
	data, err := base64.StdEncoding.DecodeString(reply["png"].(string))
	expect(err == nil, "invalid base64")
	image, err := png.Decode(bytes.NewReader(data))
	expect(err == nil && image.Bounds().Dx() >= 480 && image.Bounds().Dy() >= 260, "invalid PNG")
	_, _, _, center := image.At(image.Bounds().Dx()/2, image.Bounds().Dy()/8).RGBA()
	_, _, _, edge := image.At(0, 0).RGBA()
	expect(center > 0 && edge == 0, "transparent canvas")
	if mode == 1 {
		_, _, _, gap := image.At(image.Bounds().Dx()*388/480, image.Bounds().Dy()*35/260).RGBA()
		_, _, _, satellite := image.At(image.Bounds().Dx()*413/480, image.Bounds().Dy()*35/260).RGBA()
		expect(gap == 0 && satellite > 0, "missing separated satellite or transparent gap")
	}
	for row := 0; row < image.Bounds().Dy(); row++ {
		_, _, _, right := image.At(image.Bounds().Dx()-1, row).RGBA()
		expect(right == 0, "preview clipped at right edge")
	}
	if output := os.Getenv("DOTISLE_TEST_IMAGES"); output != "" {
		name := fmt.Sprintf("%s-%d.png", state()["activeComponent"], mode)
		if len(name) > 30 {
			name = "timer.png"
		}
		expect(os.WriteFile(filepath.Join(output, name), data, 0600) == nil, "save capture")
	}
}

func wait(key string, value any) {
	for attempt := 0; attempt < 40; attempt++ {
		if state()[key] == value {
			return
		}
		time.Sleep(75 * time.Millisecond)
	}
	panic("timeout waiting for " + key)
}

func run(exe, data string, test func()) {
	cmd := exec.Command(exe, "--demo", "--data-dir", data)
	cmd.Stdout, cmd.Stderr = os.Stdout, os.Stderr
	if err := cmd.Start(); err != nil {
		panic(err)
	}
	defer cmd.Process.Kill()
	initial := state()
	expect(initial["processId"] == float64(cmd.Process.Pid) && island.SameDataDir(initial["dataDirectory"].(string), data), "wrong process")
	wait("islandVisible", true)
	test()
	call("exit", nil)
	if err := cmd.Wait(); err != nil {
		panic(err)
	}
}

func main() {
	data, err := os.MkdirTemp("", "DotIsle-activity-")
	if err != nil {
		panic(err)
	}
	defer os.RemoveAll(data)
	os.Setenv("LYRICISLAND_TEST_PIPE", fmt.Sprintf("LyricIsland.Settings.test.cpp.%d", os.Getpid()))
	os.Setenv("DOTISLE_TEST_STORE", "1")
	settings := filepath.Join(data, "settings.json")
	wav := filepath.Join(filepath.Dir(os.Args[1]), "Assets", "Sounds", "finish.wav")
	seed, err := json.Marshal(object{"future": object{"field": 42}, "TodoSoundPath": wav, "NotificationSound": "Glass", "SoundLibraryVersion": 1})
	expect(err == nil && os.WriteFile(settings, seed, 0600) == nil, "seed settings")
	var timerID, todoID any
	run(os.Args[1], data, func() {
		checkEditor()
		checkLayout()
		checkSounds(wav)
		checkDevices()
		call("update", object{"key": "NotificationAllowedApps", "value": []string{" Example "}})
		call("update", object{"key": "NotificationWhitelistEnabled", "value": true})
		reject("update", object{"key": "NotificationHistoryDays", "value": 31})
		reject("update", object{"key": "NotificationBlockedApps", "value": []string{""}})
		expect(state()["notificationState"].(object)["listening"] == false, "demo received live notifications")
		rule := object{"name": "测试", "message": "休息", "executablePath": `C:\Demo\Editor.exe`, "trigger": "foregroundDaily"}
		rule["id"] = call("appRuleSave", rule)["id"]
		rule["revision"], rule["action"] = 1, "snoozeForeground10"
		call("appRuleAction", rule)
		reject("appRuleSave", rule)
		expect(first(state(), "appRules")["snoozeTargetMs"] == float64(600000), "rule snooze missing")
		call("update", object{"key": "SettingsTheme", "value": "Dark"})
		call("update", object{"key": "FocusCountUp", "value": true})
		call("update", object{"key": "MotionRadius", "value": 36})
		call("update", object{"key": "SpringDamping", "value": 42})
		motion := state()["settings"].(object)["Motion"].(object)
		expect(motion["Radius"] == float64(36) && motion["Spring"].(object)["Damping"] == float64(42), "motion schema")
		call("resetMotion", nil)
		reject("update", object{"key": "SettingsTheme", "value": "Bogus"})
		reject("update", object{"key": "FocusCountUp", "value": 1})
		call("toggleVisibility", nil)
		wait("islandVisible", false)
		call("expand", nil)
		wait("islandVisible", true)
		call("update", object{"key": "SystemStateHintPlacement", "value": "Bottom"})
		call("osdPreview", object{"kind": "caps", "on": true})
		wait("bottomOsdVisible", true)
		call("update", object{"key": "SystemStateHintPlacement", "value": "Island"})
		wait("bottomOsdVisible", false)
		reject("update", object{"key": "SystemStateHintPlacement", "value": "unknown"})
		call("osdPreview", object{"kind": "mic"})
		wait("osdVisible", true)
		call("update", object{"key": "SystemStateHintsEnabled", "value": false})
		expect(state()["settings"].(object)["MicrophoneMuteHintEnabled"] == false, "OSD aliases")
		wait("osdVisible", false)
		reject("osdPreview", nil)
		reject("quickReminderPreview", object{"text": "169小时后休息"})
		quick := call("quickReminderPreview", object{"text": "明天9:00交稿"})
		expect(quick["time"] == "09:00" && quick["title"] == "交稿", "parse reminder")
		quick["clientRequestId"] = "test-1"
		created := call("quickReminderCommit", quick)["id"]
		expect(created == call("quickReminderCommit", quick)["id"], "duplicate quick reminder")
		quick["clientRequestId"] = "test-2"
		reject("quickReminderCommit", quick)
		call("todoDelete", object{"id": created})
		reject("todoSave", object{"date": "2026-02-29", "time": "12:15", "title": "x"})
		todo := object{"date": "2096-02-29", "time": "23:55", "title": "整理思路"}
		todoID = call("todoSave", todo)["id"]
		todo["id"] = todoID
		snoozed := first(call("todoSnooze", object{"id": todoID, "minutes": 10}), "todos")
		expect(snoozed["snoozeUntil"] == "2096-03-01 00:05", "leap day snooze")
		call("todoComplete", todo)
		reject("todoSnooze", object{"id": todoID, "minutes": 10})
		call("todoDelete", todo)
		call("todoRestore", snoozed)
		call("islandSelect", "todos")
		wait("activeComponent", "todos")
		time.Sleep(900 * time.Millisecond)
		preview(2)
		reject("timerCreate", object{"duration": 0})
		watch := call("timerCreate", object{"mode": "stopwatch"})["id"]
		time.Sleep(125 * time.Millisecond)
		lap := first(call("timerAction", object{"id": watch, "action": "lap", "revision": 1}), "timers")
		expect(len(lap["laps"].([]any)) == 1, "lap not recorded")
		reject("timerAction", object{"id": watch, "action": "pause", "revision": 1})
		call("timerAction", object{"id": watch, "action": "delete"})
		flow := object{"name": "流程", "mode": "workflow", "stages": []object{{"seconds": 60}, {"seconds": 120}}}
		template := call("workflowTemplateSave", flow)["id"]
		flow["id"] = call("timerCreate", flow)["id"]
		flow["revision"] = 1
		call("timerWorkflowEdit", flow)
		flow["action"] = "skip"
		reject("timerAction", flow)
		flow["revision"] = 2
		stage := first(call("timerAction", flow), "timers")
		expect(stage["clock"] == "02:00", "skip")
		call("timerAction", object{"id": flow["id"], "action": "delete"})
		call("workflowTemplateDelete", template)
		call("update", object{"key": "NotificationHistoryEnabled", "value": false})
		before := state()
		countdown := call("timerCreate", object{"mode": "countdown", "duration": 1})["id"]
		wait("mutedCueCount", before["mutedCueCount"].(float64)+1)
		expect(len(state()["notificationHistory"].([]any)) == len(before["notificationHistory"].([]any)), "disabled history still recorded a cue")
		call("timerAction", object{"id": countdown, "action": "delete"})
		call("update", object{"key": "NotificationHistoryEnabled", "value": true})
		timerID = call("timerCreate", object{"mode": "pomodoro", "todoId": todoID, "focus": 1, "rest": 30})["id"]
		time.Sleep(1400 * time.Millisecond)
		timer := first(state(), "timers")
		preview(2)
		expect(first(state(), "notificationHistory")["kind"] == "timer", "missing delivered timer")
		expect(timer["phase"] == "rest" && timer["countUp"] == true && timer["name"] == todo["title"], "pomodoro phase")
		call("timerAction", object{"id": timerID, "action": "direction", "countUp": false})
		call("islandCycle", -1)
		wait("activeComponent", "music")
		preview(0)
		preview(1)
		call("update", object{"key": "IslandDualSatellite", "value": false})
		expect(state()["islandGeometry"].(object)["satellite"] == false && state()["compactWidth"] == float64(250), "satellite disabled")
		reject("islandPreview", object{"mode": 1})
		preview(1)
		call("update", object{"key": "IslandDualSatellite", "value": true})
		expect(state()["islandGeometry"].(object)["satellite"] == true && state()["compactWidth"] == float64(288), "satellite enabled")
		call("update", object{"key": "CompactWidth", "value": 480})
		call("update", object{"key": "AutoCompactWidth", "value": false})
		wait("compactTargetWidth", float64(376))
		call("update", object{"key": "AutoCompactWidth", "value": true})
		call("update", object{"key": "IslandModuleOrder", "value": []string{"focus", "devices", "verification", "music", "quota"}})
		expect(state()["components"].([]any)[0] == "timer:"+timerID.(string), "custom order did not apply")
		// 任务栏模式 6 项设置校验、启用与切换回普通岛释放
		reject("update", object{"key": "TaskbarStyle", "value": "Glass"})
		reject("update", object{"key": "TaskbarDockAlign", "value": "Center"})
		reject("update", object{"key": "TaskbarPosition", "value": 101})
		reject("update", object{"key": "TaskbarWidth", "value": 641})
		reject("update", object{"key": "TaskbarWidth", "value": 200})
		call("update", object{"key": "TaskbarStyle", "value": "Pill"})
		call("update", object{"key": "TaskbarDockAlign", "value": "Right"})
		call("update", object{"key": "TaskbarPosition", "value": 64})
		expect(state()["settings"].(object)["TaskbarDockAlign"] == "Free", "TaskbarPosition must switch align to Free")
		call("update", object{"key": "TaskbarWidth", "value": 420})
		call("update", object{"key": "TaskbarAlwaysShow", "value": false})
		call("update", object{"key": "TaskbarModeEnabled", "value": true})
		expect(state()["taskbarMode"] == true && state()["taskbarTransparent"] == false, "taskbar mode state")
		wait("taskbarVisible", true)
		call("notificationPreview", nil)
		wait("notificationVisible", true)
		call("dismissNotice", nil)
		call("update", object{"key": "TaskbarModeEnabled", "value": false})
		wait("taskbarVisible", false)
		// 在线歌词开关、音乐布局、日志收集、重启与收藏命令边界校验
		call("update", object{"key": "OnlineSongInfo", "value": false})
		call("update", object{"key": "OnlineSongInfo", "value": true})
		reject("update", object{"key": "MusicExpandedLayout", "value": "InvalidPreset"})
		call("update", object{"key": "MusicExpandedLayout", "value": "LyricFocus"})
		call("update", object{"key": "MusicExpandedLayout", "value": "Console"})
		// 材质与取色页全部材质与亚克力滑块校验
		reject("update", object{"key": "ClassicCapsuleMaterial", "value": "UnknownMat"})
		call("update", object{"key": "ClassicCapsuleMaterial", "value": "LightField"})
		call("update", object{"key": "IslandMaterial", "value": "AcrylicClassic"})
		call("update", object{"key": "MiniMaterial", "value": "LightField"})
		call("update", object{"key": "PopupMaterial", "value": "AcrylicClassic"})
		call("update", object{"key": "AcrylicCardOpacity", "value": 75})
		call("update", object{"key": "IslandColorSource", "value": "Custom"})
		call("update", object{"key": "IslandDynamicSeedColor", "value": "#6EA8FF"})
		call("update", object{"key": "ClassicCapsuleMaterial", "value": "SmokedCrystal"})
		call("update", object{"key": "IslandMaterial", "value": "SmokedCrystal"})
		call("update", object{"key": "MiniMaterial", "value": "SmokedCrystal"})
		call("update", object{"key": "PopupMaterial", "value": "SmokedCrystal"})
		call("update", object{"key": "IslandColorSource", "value": "Content"})
		expect(call("collectLogs", nil)["diagnostics"].(object)["version"] == "5.6.3", "collectLogs failed")
		expect(call("restart", nil)["skippedForTest"] == true, "restart test guard failed")
		reject("favorite", nil)
		// 第二至五批新增设置与管道命令校验
		reject("update", object{"key": "HiddenDisplay", "value": "Invalid"})
		call("update", object{"key": "HiddenDisplay", "value": "Strip"})
		call("toggleVisibility", nil)
		wait("islandVisible", true) // 贴边隐藏蓝条常驻可见
		call("toggleVisibility", nil)
		reject("update", object{"key": "CapsuleCornerRadius", "value": 4})
		call("update", object{"key": "CapsuleCornerRadius", "value": 18})
		call("update", object{"key": "ChineseTwoLine", "value": false})
		call("update", object{"key": "ChineseTwoLine", "value": true})
		call("update", object{"key": "ReduceMotionEnabled", "value": true})
		call("update", object{"key": "ReduceMotionEnabled", "value": false})
		call("update", object{"key": "ExpandedTextColor", "value": "#F8FAFC"})
		call("update", object{"key": "ExpandedComponentColor", "value": "#6EA8FF"})
		call("update", object{"key": "WeChatMessageHintsEnabled", "value": false})
		call("update", object{"key": "AutoStart", "value": true})
		expect(call("synchronize", nil)["synchronized"] == true, "synchronize failed")
		call("dismissNotice", nil)
		call("clearError", nil)
		call("pendingActionSeen", nil)
		expect(call("notificationSourceIcon", object{"appId": "DotIsle.Test"})["available"] == false, "test pipe icon extraction")
		expect(state()["capabilities"].(object)["taskbarMode"] == true && state()["capabilities"].(object)["qqTransport"] == true && state()["capabilities"].(object)["onlineLyrics"] == true && state()["capabilities"].(object)["favoriteAction"] == true, "capabilities mismatch")
	})
	run(os.Args[1], data, func() {
		snapshot := state()
		expect(snapshot["settings"].(object)["TaskbarStyle"] == "Pill" && snapshot["settings"].(object)["TaskbarWidth"] == float64(420) && snapshot["settings"].(object)["TaskbarPosition"] == float64(64) && snapshot["settings"].(object)["TaskbarAlwaysShow"] == false, "taskbar settings restore")
		expect(snapshot["settings"].(object)["HiddenDisplay"] == "Strip" && snapshot["settings"].(object)["CapsuleCornerRadius"] == float64(18), "extended settings restore")
		expect(call("historyOpen", object{"sourceId": "DotIsle.Test"})["skippedForTest"] == true, "historyOpen test guard")
		expect(snapshot["settings"].(object)["SelectedSources"] == "Netease;Spotify", "player settings restore")
		expect(snapshot["settings"].(object)["TodoSoundPath"] == wav && snapshot["settings"].(object)["TodoSoundSource"] == "Custom", "lost sound on restart")
		expect(first(snapshot, "notificationHistory")["kind"] == "timer", "history restore")
		reject("historyClear", object{"kind": "unknown"})
		expect(len(call("historyClear", object{"kind": "todo"})["history"].([]any)) > 0, "other history cleared")
		expect(len(call("historyClear", nil)["history"].([]any)) == 0, "clear all history")
		expect(snapshot["focusStats"].(object)["todayMs"].(float64) >= 1000, "missing focus stats")
		expect(snapshot["screenTime"].(object)["todayObservedMs"].(float64) > 0, "missing screen time")
		rule := first(snapshot, "appRules")
		expect(rule["snoozeTargetMs"] == float64(600000) && rule["revision"] == float64(2), "rule checkpoint lost")
		call("appRuleClearUsage", nil)
		expect(first(state(), "appRules")["snoozeTargetMs"] == float64(0), "reset usage")
		call("appRuleAction", object{"id": rule["id"], "action": "delete", "revision": 2})
		expect(len(state()["appRules"].([]any)) == 0, "rule delete failed")
		timer := first(snapshot, "timers")
		expect(timer["id"] == timerID && timer["running"] == false && timer["countUp"] == false && timer["phase"] == "rest", "timer restore")
		expect(first(snapshot, "todos")["id"] == todoID, "todo restore")
		expect(snapshot["settingsDark"] == true && snapshot["settings"].(object)["future"].(object)["field"] == float64(42), "settings restore")
	})
	path := filepath.Join(data, "timers.json")
	expect(os.WriteFile(path, []byte("broken"), 0600) == nil, "seed malformed file")
	run(os.Args[1], data, func() {
		expect(state()["timerError"] != nil, "missing storage error")
		reject("timerCreate", object{"duration": 5})
	})
	bytes, err := os.ReadFile(path)
	expect(err == nil && string(bytes) == "broken", "corrupt file overwritten")
	bytes, err = os.ReadFile(settings)
	expect(err == nil && json.Valid(bytes), "invalid persisted settings")
	fmt.Println("PASS: Go protocol, display, layout, transport, progress, devices, muted sounds, OSD, tasks, timers, automation, statistics, history, recovery and corruption handling")
}
