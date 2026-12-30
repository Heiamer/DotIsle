package ui

import "strings"

// MediaSessionItem represents a single SMTC playback session exposed by state.media.sessions.
type MediaSessionItem struct {
	StableKey   string
	SourceAppID string
	Title       string
	Playing     bool
	IsSelected  bool
}

// MediaControlState is the parsed pure-Go snapshot of state.media for Control Center views.
type MediaControlState struct {
	HasTrack         bool
	Title            string
	Artist           string
	Source           string
	Playing          bool
	CanSeek          bool
	SeekStatus       string
	RepeatMode       string
	CanChangeRepeat  bool
	ShuffleActive    bool
	CanChangeShuffle bool
	SessionCount     int
	SessionIndex     int
	SessionLocked    bool
	LockedSessionKey string
	Sessions         []MediaSessionItem
}

// ParseMediaControlState extracts real media capabilities and multi-session state
// from the live IPC snapshot without fabricating capability bits or sessions.
func ParseMediaControlState(root map[string]any) MediaControlState {
	var out MediaControlState
	if root == nil {
		return out
	}
	media, _ := root["media"].(map[string]any)
	if media == nil {
		// Backward-compatible top-level read for older snapshots.
		out.Title = stateString(root, "", "title")
		out.Artist = stateString(root, "", "artist")
		out.Source = stateString(root, "", "player")
		out.Playing = stateBool(root, "isPlaying")
		out.CanSeek = stateBool(root, "canSeek")
		out.SeekStatus = stateString(root, "", "seekStatus")
		out.HasTrack = out.Title != "" || out.Playing
		return out
	}

	out.Title = stateString(media, "", "title")
	out.Artist = stateString(media, "", "artist")
	out.Source = stateString(media, stateString(root, "", "player"), "source")
	out.Playing = stateBool(media, "playing")
	out.CanSeek = stateBool(media, "canSeek")
	out.SeekStatus = stateString(media, "", "seekStatus")
	out.RepeatMode = normalizeRepeatMode(stateString(media, "none", "repeatMode"))
	out.CanChangeRepeat = stateBool(media, "canChangeRepeat")
	out.ShuffleActive = stateBool(media, "shuffleActive")
	out.CanChangeShuffle = stateBool(media, "canChangeShuffle")
	out.SessionLocked = stateBool(media, "sessionLocked")
	out.LockedSessionKey = stateString(media, "", "lockedSessionKey")
	if c, ok := stateFloat(media, "sessionCount"); ok && c > 0 {
		out.SessionCount = int(c)
	}
	if idx, ok := stateFloat(media, "sessionIndex"); ok && idx >= 0 {
		out.SessionIndex = int(idx)
	}
	if rawSessions, ok := media["sessions"].([]any); ok && len(rawSessions) > 0 {
		out.Sessions = make([]MediaSessionItem, 0, len(rawSessions))
		for _, item := range rawSessions {
			m, ok := item.(map[string]any)
			if !ok {
				continue
			}
			key := strings.TrimSpace(stateString(m, "", "stableKey"))
			if key == "" {
				continue
			}
			out.Sessions = append(out.Sessions, MediaSessionItem{
				StableKey:   key,
				SourceAppID: strings.TrimSpace(stateString(m, "", "sourceAppId")),
				Title:       strings.TrimSpace(stateString(m, "", "title")),
				Playing:     stateBool(m, "playing"),
				IsSelected:  stateBool(m, "isSelected"),
			})
		}
		if out.SessionCount == 0 {
			out.SessionCount = len(out.Sessions)
		}
	}
	out.HasTrack = out.Title != "" || out.Playing || len(out.Sessions) > 0
	return out
}

func normalizeRepeatMode(raw string) string {
	switch strings.ToLower(strings.TrimSpace(raw)) {
	case "track", "one", "single":
		return "track"
	case "list", "all", "playlist":
		return "list"
	default:
		return "none"
	}
}

// RepeatModeLabel returns a Simplified Chinese label for the current repeat mode.
func RepeatModeLabel(mode string) string {
	switch normalizeRepeatMode(mode) {
	case "track":
		return "单曲循环"
	case "list":
		return "列表循环"
	default:
		return "顺序播放"
	}
}

// SessionDisplayLabel formats a concise Simplified Chinese display name for a media session pill.
func SessionDisplayLabel(item MediaSessionItem) string {
	name := strings.TrimSpace(item.SourceAppID)
	if name == "" {
		name = strings.TrimSpace(item.StableKey)
	}
	lower := strings.ToLower(name)
	switch {
	case strings.Contains(lower, "cloudmusic") || strings.Contains(lower, "netease"):
		name = "网易云音乐"
	case strings.Contains(lower, "qqmusic"):
		name = "QQ 音乐"
	case strings.Contains(lower, "spotify"):
		name = "Spotify"
	case strings.Contains(lower, "kugou"):
		name = "酷狗音乐"
	case strings.Contains(lower, "kuwo"):
		name = "酷我音乐"
	case strings.Contains(lower, "msedge"):
		name = "Edge"
	case strings.Contains(lower, "chrome"):
		name = "Chrome"
	case strings.Contains(lower, "firefox"):
		name = "Firefox"
	default:
		if idx := strings.LastIndexAny(name, `/\`); idx >= 0 && idx+1 < len(name) {
			name = name[idx+1:]
		}
		name = strings.TrimSuffix(name, ".exe")
		name = strings.TrimSuffix(name, ".EXE")
	}
	if item.Playing {
		return name + " · 播放中"
	}
	return name
}
