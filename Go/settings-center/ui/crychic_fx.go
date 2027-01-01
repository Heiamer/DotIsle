package ui

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"slices"
	"strings"
	"sync"
	"time"

	"dotisle/settings/themes"
	"github.com/ELY-Open-Source/CrychicUI/display"
	"github.com/ELY-Open-Source/CrychicUI/feedback"
	crychicicon "github.com/ELY-Open-Source/CrychicUI/icon"
	"github.com/ELY-Open-Source/CrychicUI/kit"
	"github.com/ELY-Open-Source/CrychicUI/sound"
	"github.com/egoist/mygo/ui"
)

// mapToneToCrychicBadge 将点屿语义状态令牌映射为 CrychicUI display.BadgeVariant。
func mapToneToCrychicBadge(tone themes.StatusTone60) display.BadgeVariant {
	switch tone {
	case themes.ToneAccent:
		return display.BadgeAccent
	case themes.ToneSuccess:
		return display.BadgeSuccess
	case themes.ToneWarning:
		return display.BadgeWarning
	case themes.ToneCritical:
		return display.BadgeDanger
	default:
		return display.BadgeNeutral
	}
}

// mapToneToCrychicAlert 将点屿语义状态令牌映射为 CrychicUI feedback.Tone。
func mapToneToCrychicAlert(tone themes.StatusTone60) feedback.Tone {
	switch tone {
	case themes.ToneSuccess:
		return feedback.ToneSuccess
	case themes.ToneWarning:
		return feedback.ToneWarning
	case themes.ToneCritical:
		return feedback.ToneDanger
	default:
		return feedback.ToneInfo
	}
}

var (
	crychicIconsOnce sync.Once
	crychicIconList  []string
)

func hasCrychicIcon(name string) bool {
	crychicIconsOnce.Do(func() {
		crychicIconList = crychicicon.Names()
	})
	_, ok := slices.BinarySearch(crychicIconList, name)
	return ok
}

// mapIconToCrychicLucide 将点屿内部图标名安全映射到 CrychicUI/icon 内置 Lucide 名称（自动校验存在性，绝不 panic）。
func mapIconToCrychicLucide(name string) string {
	alias := map[string]string{
		"music_note":    "music",
		"light_mode":    "sun",
		"dark_mode":     "moon",
		"checklist":     "list-checks",
		"list_todo":     "list-checks",
		"notifications": "bell",
		"bolt":          "zap",
		"settings":      "settings",
		"sliders":       "sliders-horizontal",
		"warning":       "triangle-alert",
		"play_arrow":    "play",
		"skip_previous": "skip-back",
		"skip_next":     "skip-forward",
		"add":           "plus",
		"restart_alt":   "refresh-cw",
		"delete":        "trash-2",
		"close":         "x",
		"favorite":      "heart",
		"arrow_back":    "arrow-left",
		"arrow_forward": "arrow-right",
		"storage":       "hard-drive",
		"open_with":     "move",
		"eco":           "leaf",
		"more_horiz":    "ellipsis",
		"volume_up":     "volume-2",
	}
	if mapped, ok := alias[name]; ok && hasCrychicIcon(mapped) {
		return mapped
	}
	kebab := strings.ReplaceAll(strings.TrimSpace(name), "_", "-")
	if kebab != "" && hasCrychicIcon(kebab) {
		return kebab
	}
	return "inbox"
}

var (
	crychicSoundOnce sync.Once
	crychicSoundMu   sync.Mutex
	crychicLastCue   sound.Cue
	crychicLastAt    time.Time
)

func initCrychicSound() {
	crychicSoundOnce.Do(func() {
		// 按用户要求默认关闭控制中心按钮/控件点击合成声效（保留 12 款提醒音效）
		sound.SetEnabled(false)
		sound.SetVolume(0.36)
	})
}

// playCenterCue 播放 CrychicUI 原生合成交互微音效（测试环境由 CrychicUI/sound 自动静音，并做 18ms 防重入去抖）。
func playCenterCue(cue sound.Cue) {
	initCrychicSound()
	now := time.Now()
	crychicSoundMu.Lock()
	if cue == crychicLastCue && now.Sub(crychicLastAt) < 18*time.Millisecond {
		crychicSoundMu.Unlock()
		return
	}
	crychicLastCue = cue
	crychicLastAt = now
	crychicSoundMu.Unlock()
	sound.Play(cue)
}

func playToggleCue() { playCenterCue(sound.Toggle) }
func playSelectCue() { playCenterCue(sound.Select) }
func playOpenCue()   { playCenterCue(sound.Open) }
func playCloseCue()  { playCenterCue(sound.Close) }

// poseOnlySnappy 仅对姿态（按压 Scale / 位移）启用 MyGo 1.0 物理弹簧过渡，
// 避免控制中心状态快照刷新重建树时按钮 Hover 背景色反复从默认色闪到悬停色。
var poseOnlySnappy = ui.Animate(&ui.Transition{Animation: ui.Snappy, Pose: true})

// crychicPress 复用 CrychicUI/kit 统一按压回弹手感（0.97 缩放 + 姿态弹簧，不闪 Hover 背景）。
func crychicPress(e ui.Element) ui.Element {
	if e.Valid() {
		return kit.Press(e).Style(poseOnlySnappy)
	}
	return e
}

// isLiveTelemetryPage 判断当前控制中心页面是否展示高频跳变的实时播放秒数/计时/监控数据。
func (a *App) isLiveTelemetryPage() bool {
	switch a.Page {
	case PageHome, PageFocus60, PageFocus, PageTodos, PageQuota60:
		return true
	case PageIsland60:
		// 仅基础页的播放器与动效预演需要跟随高频帧，其余配置页只需响应配置与切歌变化
		return a.islandBaseTab == islandMotionStage60 || a.islandBaseTab == 0
	default:
		return false
	}
}

// hasActiveModalDialog 判断控制中心当前是否打开了任意模态弹窗或编辑器，
// 打开期间暂停背景心跳触发的整树重建，避免弹窗半透明闪烁、滚动回弹或打断表单输入。
func (a *App) hasActiveModalDialog() bool {
	if a == nil {
		return false
	}
	return a.showSponsorDialog ||
		a.showOfflineRecovery ||
		a.showQuickReminder ||
		a.showRuleDialog ||
		a.todoDialog ||
		focusDialog.kind != fdNone ||
		a.cityPrompt != nil ||
		a.widgetEditor != nil ||
		a.overviewEditor != nil ||
		a.fontPicker != nil ||
		a.picker != nil ||
		a.wechatWarning != nil ||
		a.backup.confirmResetOpen ||
		a.backup.confirmImportOpen ||
		a.quotaSources.open ||
		a.mailOpen ||
		a.paletteOpen ||
		a.overview.manage ||
		a.updateNotes != nil ||
		a.gestureTutorial != nil
}

// shouldRefreshForPacket 在静态设置页过滤仅因后台播放进度/逐字歌词/频谱心跳导致的无效整树重建，
// 彻底消灭「后台放歌时静态设置页按钮和卡片一闪一闪」的现象；单元测试（a.Win == nil）始终放行。
func (a *App) shouldRefreshForPacket(state map[string]any, connected bool, connErr string) bool {
	if a == nil || a.Win == nil {
		if a != nil {
			a.lastPacketDigest60 = ""
			a.lastPacketPage60 = a.Page
		}
		return true
	}
	// 任意模态弹窗打开期间暂停背景心跳整树重建，防止弹窗半透明闪烁、滚动条回弹或输入中断
	if a.hasActiveModalDialog() {
		return false
	}
	// 写邮件时同样暂停，避免打断输入法组字
	if a.Page == PageMail60 && a.mail.composing {
		return false
	}
	// 灵动岛模块拖拽排序期间暂停外部心跳整树覆盖，避免重置拖拽态或导致落点错位跳底
	if a.islandModuleDrag60.key != "" {
		return false
	}
	// 专注/待办页输入新待办或行内编辑期间暂停高频心跳整树重建，避免打断打字与中文 IME 组字
	if (a.Page == PageFocus60 || a.Page == PageTodos || a.Page == PageHome) &&
		(a.todoEditID60 != "" || a.todoInputFocused60 || strings.TrimSpace(a.todoDraft60) != "") {
		return false
	}
	if a.isLiveTelemetryPage() {
		a.lastPacketDigest60 = ""
		a.lastPacketPage60 = a.Page
		return true
	}
	filtered := make(map[string]any, 16)
	filtered["connected"] = connected
	filtered["connErr"] = connErr
	filtered["page"] = a.Page
	if state != nil {
		for k, v := range state {
			switch k {
			case "renderFrames", "position", "elapsed", "progress", "age", "audioPulse", "musicPulse",
				"wordFraction", "wordStart", "wordEnd", "wordDuration",
				"line", "currentLine", "prevLine", "nextLine", "lyric", "lyricFrame", "translation",
				"musicPreview", "media", "compactSecondary", "compactWidth", "compactTargetWidth",
				"screenTime", "systemMetrics", "cpuPercent", "memoryPercent", "netUpBps", "netDownBps",
				"timestamp", "nowMs", "uptimeMs":
				continue
			default:
				filtered[k] = v
			}
		}
	}
	raw, err := json.Marshal(filtered)
	if err != nil {
		return true
	}
	sum := sha256.Sum256(raw)
	digest := fmt.Sprintf("%d:%s", a.Page, hex.EncodeToString(sum[:12]))
	if a.lastPacketPage60 == a.Page && a.lastPacketDigest60 == digest {
		return false
	}
	a.lastPacketPage60 = a.Page
	a.lastPacketDigest60 = digest
	return true
}
