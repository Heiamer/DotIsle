package widgetdeck

import (
	"maps"
	"strings"
)

// ReplaceUndoSnapshot 记录「替换当前桌面」前的真实桌面小组件列表与光学材质参数。
// 遵循零伪造原则：空桌面记录为空列表，绝不编造默认组件。
type ReplaceUndoSnapshot struct {
	Active       bool
	DeckName     string
	Widgets      []map[string]any
	Glass        map[string]any
	AppliedCount int
}

// CaptureReplaceUndoSnapshot 深拷贝当前真实桌面状态，供替换后一键撤销还原。
func CaptureReplaceUndoSnapshot(deckName string, liveWidgets []any, glass map[string]any, appliedCount int) ReplaceUndoSnapshot {
	snap := ReplaceUndoSnapshot{
		Active:       true,
		DeckName:     strings.TrimSpace(deckName),
		Widgets:      make([]map[string]any, 0, len(liveWidgets)),
		AppliedCount: appliedCount,
	}
	for _, raw := range liveWidgets {
		m, ok := raw.(map[string]any)
		if !ok {
			continue
		}
		kind, _ := m["kind"].(string)
		if strings.TrimSpace(kind) == "" {
			continue
		}
		snap.Widgets = append(snap.Widgets, cloneWidgetRecord(m))
	}
	if len(glass) > 0 {
		snap.Glass = deepCloneMap(glass)
	}
	return snap
}

// BuildRestorePayloads 将快照转换为可直接下发至 widgetAdd 的完整载荷列表（保留坐标、锁定、显示器与叠放关系）。
func (s ReplaceUndoSnapshot) BuildRestorePayloads() []map[string]any {
	if !s.Active || len(s.Widgets) == 0 {
		return nil
	}
	out := make([]map[string]any, 0, len(s.Widgets))
	for _, w := range s.Widgets {
		out = append(out, cloneWidgetRecord(w))
	}
	return out
}

func cloneWidgetRecord(src map[string]any) map[string]any {
	dst := make(map[string]any, len(src))
	for k, v := range src {
		if k == "revision" {
			continue
		}
		switch typed := v.(type) {
		case map[string]any:
			dst[k] = deepCloneMap(typed)
		case []any:
			dst[k] = deepCloneSlice(typed)
		default:
			dst[k] = v
		}
	}
	return dst
}

func deepCloneMap(src map[string]any) map[string]any {
	if src == nil {
		return nil
	}
	dst := make(map[string]any, len(src))
	for k, v := range src {
		switch typed := v.(type) {
		case map[string]any:
			dst[k] = deepCloneMap(typed)
		case []any:
			dst[k] = deepCloneSlice(typed)
		default:
			dst[k] = v
		}
	}
	_ = maps.Clone[map[string]any]
	return dst
}

func deepCloneSlice(src []any) []any {
	if src == nil {
		return nil
	}
	dst := make([]any, len(src))
	for i, v := range src {
		switch typed := v.(type) {
		case map[string]any:
			dst[i] = deepCloneMap(typed)
		case []any:
			dst[i] = deepCloneSlice(typed)
		default:
			dst[i] = v
		}
	}
	return dst
}
