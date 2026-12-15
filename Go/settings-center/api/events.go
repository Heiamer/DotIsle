package api

import (
	"encoding/json"
	"net/http"
	"reflect"
	"sort"
	"sync"
	"time"

	"golang.org/x/net/websocket"
)

var statePollInterval = 700 * time.Millisecond

var eventNames = []string{
	"activity", "playback", "timers", "todos", "notifications", "plugins",
	"settings", "update", "widgets", "state", "display", "command",
}

type eventHub struct {
	mu          sync.Mutex
	subscribers map[chan []byte]struct{}
	closed      bool
}

func newEventHub() *eventHub {
	return &eventHub{subscribers: make(map[chan []byte]struct{})}
}

func (h *eventHub) subscribe() (<-chan []byte, func()) {
	ch := make(chan []byte, 64)
	h.mu.Lock()
	if h.closed {
		h.mu.Unlock()
		close(ch)
		return ch, func() {}
	}
	h.subscribers[ch] = struct{}{}
	h.mu.Unlock()
	var once sync.Once
	return ch, func() {
		once.Do(func() {
			h.mu.Lock()
			if _, ok := h.subscribers[ch]; ok {
				delete(h.subscribers, ch)
				close(ch)
			}
			h.mu.Unlock()
		})
	}
}

func (h *eventHub) publish(message any) {
	raw, err := json.Marshal(message)
	if err != nil {
		return
	}
	h.mu.Lock()
	defer h.mu.Unlock()
	if h.closed {
		return
	}
	for ch := range h.subscribers {
		select {
		case ch <- raw:
		default:
			// Keep the newest event for a slow subscriber instead of stalling the
			// command or display request that produced it.
			select {
			case <-ch:
			default:
			}
			select {
			case ch <- raw:
			default:
			}
		}
	}
}

func (h *eventHub) close() {
	h.mu.Lock()
	defer h.mu.Unlock()
	if h.closed {
		return
	}
	h.closed = true
	for ch := range h.subscribers {
		delete(h.subscribers, ch)
		close(ch)
	}
}

func (s *Service) publishEvent(event string, data map[string]any, changed []string) {
	if s.hub == nil {
		return
	}
	message := map[string]any{
		"type":      "event",
		"event":     event,
		"data":      data,
		"timestamp": time.Now().UTC().Format(time.RFC3339Nano),
	}
	if len(changed) > 0 {
		message["changed"] = changed
	}
	s.hub.publish(message)
}

func (s *Service) publishStateMessage(data map[string]any, changed, categories []string) {
	if s.hub == nil {
		return
	}
	s.hub.publish(map[string]any{
		"type":       "event",
		"event":      "state",
		"categories": categories,
		"changed":    changed,
		"data":       data,
		"timestamp":  time.Now().UTC().Format(time.RFC3339Nano),
	})
}

// PublishSnapshot feeds a native state snapshot into the event hub. Callers can
// use it to forward the existing island state pump without waiting for polling.
func (s *Service) PublishSnapshot(state map[string]any) {
	s.observeState(state)
}

func (s *Service) observeState(state map[string]any) {
	if state == nil {
		return
	}
	normalized := normalizeStateForEvents(state)
	clone := cloneJSONMap(state)
	s.stateMu.Lock()
	if s.lastNormalized == nil {
		s.lastState = clone
		s.lastNormalized = normalized
		s.stateMu.Unlock()
		return
	}
	changed := changedStateKeys(s.lastNormalized, normalized)
	s.lastState = clone
	s.lastNormalized = normalized
	s.stateMu.Unlock()
	if len(changed) == 0 {
		return
	}
	data := make(map[string]any, len(changed))
	byCategory := make(map[string]map[string]any)
	for _, key := range changed {
		value := state[key]
		data[key] = value
		category := eventCategory(key)
		if byCategory[category] == nil {
			byCategory[category] = make(map[string]any)
		}
		byCategory[category][key] = value
	}
	categories := sortedMapKeys(byCategory)
	s.publishStateMessage(data, changed, categories)
	for _, category := range categories {
		if category == "state" {
			continue
		}
		keys := sortedMapKeys(byCategory[category])
		s.publishEvent(category, byCategory[category], keys)
	}
}

func normalizeStateForEvents(state map[string]any) map[string]any {
	out := cloneJSONMap(state)
	delete(out, "renderFrames")
	if timers, ok := out["timers"].([]any); ok {
		for _, raw := range timers {
			item, ok := raw.(map[string]any)
			if !ok {
				continue
			}
			for _, volatile := range []string{"elapsedMs", "clock", "progress", "remainingMs", "subtitle"} {
				delete(item, volatile)
			}
		}
	}
	if media, ok := out["media"].(map[string]any); ok {
		delete(media, "position")
	}
	return out
}

func cloneJSONMap(value map[string]any) map[string]any {
	if value == nil {
		return nil
	}
	raw, err := json.Marshal(value)
	if err != nil {
		return value
	}
	var out map[string]any
	if err := json.Unmarshal(raw, &out); err != nil {
		return value
	}
	return out
}

func changedStateKeys(previous, next map[string]any) []string {
	keys := make(map[string]struct{}, len(previous)+len(next))
	for key := range previous {
		keys[key] = struct{}{}
	}
	for key := range next {
		keys[key] = struct{}{}
	}
	changed := make([]string, 0)
	for key := range keys {
		if !reflect.DeepEqual(previous[key], next[key]) {
			changed = append(changed, key)
		}
	}
	sort.Strings(changed)
	return changed
}

func eventCategory(key string) string {
	switch {
	case key == "activeComponent", key == "components", key == "dockMode",
		key == "islandGeometry", key == "compactTargetWidth", key == "compactWidth",
		key == "compactSecondary", key == "compactHeight", key == "taskbarMode",
		key == "taskbarVisible", key == "taskbarSuppressed", key == "taskbarTopDock",
		key == "taskbarTransparent", key == "bottomOsdVisible", key == "persistent",
		key == "pendingPage", key == "pendingRequestId", key == "pendingCenterAction",
		key == "gesturePractice", key == "idleFallbackStatus":
		return "activity"
	case key == "media", key == "musicPreview":
		return "playback"
	case key == "timers", key == "timerError", key == "templates", key == "focusResume",
		key == "workflowTemplateError":
		return "timers"
	case key == "todos", key == "today", key == "now", key == "todoError":
		return "todos"
	case key == "notificationState", key == "notificationHistory", key == "historyError",
		key == "notificationVisible", key == "deviceMonitoring", key == "deviceVisible",
		key == "osdVisible", key == "capsuleAlertVisible", key == "deviceBatteries",
		key == "systemMetrics", key == "reminderPlugins", key == "hydrationToday":
		return "notifications"
	case key == "plugins", key == "pluginError":
		return "plugins"
	case key == "softwareUpdate", key == "updateChannel", key == "updateSource":
		return "update"
	case key == "weather", key == "widgetData", key == "desktopWidgets", key == "overviewWidgets":
		return "widgets"
	case key == "settings", key == "settingsDark", key == "capabilities":
		return "settings"
	default:
		return "state"
	}
}

func sortedMapKeys[T any](values map[string]T) []string {
	keys := make([]string, 0, len(values))
	for key := range values {
		keys = append(keys, key)
	}
	sort.Strings(keys)
	return keys
}

func (s *Service) serveWebSocket(w http.ResponseWriter, r *http.Request) {
	if s.hub == nil {
		writeError(w, http.StatusServiceUnavailable, "event stream is unavailable")
		return
	}
	server := websocket.Server{
		Handshake: func(config *websocket.Config, req *http.Request) error { return nil },
		Handler: websocket.Handler(func(ws *websocket.Conn) {
			s.handleWebSocket(ws)
		}),
	}
	server.ServeHTTP(w, r)
}

func (s *Service) handleWebSocket(ws *websocket.Conn) {
	// The HTTP server's short read/write timeouts must not tear down a long-lived
	// event stream after hijacking.
	_ = ws.SetDeadline(time.Time{})
	ws.PayloadType = websocket.TextFrame
	events, unsubscribe := s.hub.subscribe()
	defer unsubscribe()

	hello := map[string]any{
		"type":       "hello",
		"apiVersion": 1,
		"events":     append([]string(nil), eventNames...),
		"timestamp":  time.Now().UTC().Format(time.RFC3339Nano),
	}
	s.stateMu.Lock()
	if s.lastState != nil {
		hello["state"] = s.lastState
	}
	s.stateMu.Unlock()
	if raw, err := json.Marshal(hello); err == nil {
		if err := websocket.Message.Send(ws, string(raw)); err != nil {
			return
		}
	}

	disconnected := make(chan struct{})
	go func() {
		defer close(disconnected)
		var message string
		for {
			if err := websocket.Message.Receive(ws, &message); err != nil {
				return
			}
		}
	}()

	for {
		select {
		case raw, ok := <-events:
			if !ok {
				return
			}
			if err := websocket.Message.Send(ws, string(raw)); err != nil {
				return
			}
		case <-disconnected:
			return
		case <-s.ctx.Done():
			_ = ws.Close()
			return
		}
	}
}
