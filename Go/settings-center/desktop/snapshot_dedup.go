package desktop

import (
	"crypto/sha256"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"math"
	"slices"
	"sync"
)

// widgetSnapshotKeys lists the top-level state keys forwarded to the native
// desktop widget host alongside forwarded settings fields.
var widgetSnapshotKeys = [...]string{
	"displays",
	"desktopWidgets",
	"plugins",
	"widgetData",
	"systemMetrics",
	"deviceBatteries",
	"weather",
	"media",
	"timers",
	"todos",
	"focusStats",
	"screenTime",
	"hydrationToday",
	"reminderPlugins",
	"aiQuota",
	"aiSessions",
	"calendar",
	"widgetPeekPulse",
	"processId",
}

// BuildWidgetSnapshot extracts the normalized desktop-widget payload from the
// full center state snapshot.
func BuildWidgetSnapshot(state map[string]any) map[string]any {
	settings, _ := state["settings"].(map[string]any)
	forwardedSettings := map[string]any{"WeatherCity": nil}
	if settings != nil {
		forwardedSettings["WeatherCity"] = settings["WeatherCity"]
		if glass, ok := settings["DesktopWidgetGlass"]; ok && glass != nil {
			forwardedSettings["DesktopWidgetGlass"] = glass
		}
		if theme, ok := settings["SettingsTheme"]; ok && theme != nil {
			forwardedSettings["SettingsTheme"] = theme
		}
		if anim, ok := settings["Animation"]; ok && anim != nil {
			forwardedSettings["Animation"] = anim
		}
		if reduceMotion, ok := settings["ReduceMotionEnabled"]; ok && reduceMotion != nil {
			forwardedSettings["ReduceMotionEnabled"] = reduceMotion
		}
	}
	snapshot := make(map[string]any, len(widgetSnapshotKeys)+1)
	snapshot["settings"] = forwardedSettings
	for _, key := range widgetSnapshotKeys {
		if value, ok := state[key]; ok {
			snapshot[key] = value
		}
	}
	// musicPreview also carries playback progress; forwarding it whole would
	// defeat deduplication, and widgets only need the cover file.
	if preview, ok := state["musicPreview"].(map[string]any); ok {
		if cover, ok := preview["coverPath"].(string); ok && cover != "" {
			snapshot["musicPreview"] = map[string]any{"coverPath": cover}
		}
	}
	return snapshot
}

// SnapshotDeduplicator detects structural changes in the normalized desktop
// widget snapshot before JSON serialization and named-pipe/stdin dispatch.
// It is safe for concurrent use across goroutines.
type SnapshotDeduplicator struct {
	mu          sync.Mutex
	initialized bool
	lastDigest  [sha256.Size]byte
}

// Reset clears the last-pushed digest so the next PreparePush call is forced
// to serialize and push even if the snapshot matches a previously sent state
// (used on initial host startup and after host disconnect/reconnect).
func (d *SnapshotDeduplicator) Reset() {
	d.mu.Lock()
	d.initialized = false
	d.lastDigest = [sha256.Size]byte{}
	d.mu.Unlock()
}

// PreparePush normalizes state and checks whether any desktop-widget field has
// changed since the last pushed snapshot. When unchanged, it returns (nil, false, nil)
// without calling json.Marshal. When changed (or on the first call after creation
// or Reset), it marshals the normalized snapshot with a trailing newline and
// returns (raw, true, nil).
func (d *SnapshotDeduplicator) PreparePush(state map[string]any) ([]byte, bool, error) {
	snapshot := BuildWidgetSnapshot(state)
	digest := digestNormalizedSnapshot(snapshot)

	d.mu.Lock()
	if d.initialized && digest == d.lastDigest {
		d.mu.Unlock()
		return nil, false, nil
	}
	d.mu.Unlock()

	raw, err := json.Marshal(snapshot)
	if err != nil {
		return nil, false, err
	}
	raw = append(raw, '\n')

	d.mu.Lock()
	// Re-check under lock in case a concurrent goroutine already pushed the same digest.
	if d.initialized && digest == d.lastDigest {
		d.mu.Unlock()
		return nil, false, nil
	}
	d.initialized = true
	d.lastDigest = digest
	d.mu.Unlock()
	return raw, true, nil
}

func digestNormalizedSnapshot(snapshot map[string]any) [sha256.Size]byte {
	h := sha256.New()
	var scratch [8]byte
	hashAny(h, &scratch, snapshot)
	var out [sha256.Size]byte
	h.Sum(out[:0])
	return out
}

func hashTagLen(h interface{ Write([]byte) (int, error) }, scratch *[8]byte, tag byte, n uint64) {
	_, _ = h.Write([]byte{tag})
	binary.LittleEndian.PutUint64(scratch[:], n)
	_, _ = h.Write(scratch[:])
}

func hashFloat64(h interface{ Write([]byte) (int, error) }, scratch *[8]byte, v float64) {
	if v == 0 {
		v = 0 // normalize -0.0 to +0.0
	}
	_, _ = h.Write([]byte{'f'})
	binary.LittleEndian.PutUint64(scratch[:], math.Float64bits(v))
	_, _ = h.Write(scratch[:])
}

func hashAny(h interface{ Write([]byte) (int, error) }, scratch *[8]byte, v any) {
	switch val := v.(type) {
	case nil:
		_, _ = h.Write([]byte{'n'})
	case bool:
		if val {
			_, _ = h.Write([]byte{'T'})
		} else {
			_, _ = h.Write([]byte{'F'})
		}
	case string:
		hashTagLen(h, scratch, 's', uint64(len(val)))
		_, _ = h.Write([]byte(val))
	case float64:
		hashFloat64(h, scratch, val)
	case float32:
		hashFloat64(h, scratch, float64(val))
	case int:
		hashFloat64(h, scratch, float64(val))
	case int8:
		hashFloat64(h, scratch, float64(val))
	case int16:
		hashFloat64(h, scratch, float64(val))
	case int32:
		hashFloat64(h, scratch, float64(val))
	case int64:
		hashTagLen(h, scratch, 'i', uint64(val))
	case uint:
		hashTagLen(h, scratch, 'u', uint64(val))
	case uint8:
		hashTagLen(h, scratch, 'u', uint64(val))
	case uint16:
		hashTagLen(h, scratch, 'u', uint64(val))
	case uint32:
		hashTagLen(h, scratch, 'u', uint64(val))
	case uint64:
		hashTagLen(h, scratch, 'u', val)
	case json.Number:
		s := string(val)
		hashTagLen(h, scratch, 'N', uint64(len(s)))
		_, _ = h.Write([]byte(s))
	case []any:
		hashTagLen(h, scratch, '[', uint64(len(val)))
		for _, item := range val {
			hashAny(h, scratch, item)
		}
	case map[string]any:
		hashTagLen(h, scratch, '{', uint64(len(val)))
		if len(val) == 1 {
			for k, elem := range val {
				hashTagLen(h, scratch, 'k', uint64(len(k)))
				_, _ = h.Write([]byte(k))
				hashAny(h, scratch, elem)
			}
			return
		}
		keys := make([]string, 0, len(val))
		for k := range val {
			keys = append(keys, k)
		}
		slices.Sort(keys)
		for _, k := range keys {
			hashTagLen(h, scratch, 'k', uint64(len(k)))
			_, _ = h.Write([]byte(k))
			hashAny(h, scratch, val[k])
		}
	case []map[string]any:
		hashTagLen(h, scratch, '[', uint64(len(val)))
		for _, item := range val {
			hashAny(h, scratch, item)
		}
	default:
		s := fmt.Sprintf("%T:%v", val, val)
		hashTagLen(h, scratch, '?', uint64(len(s)))
		_, _ = h.Write([]byte(s))
	}
}
