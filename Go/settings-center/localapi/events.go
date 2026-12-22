package localapi

import (
	"encoding/json"
	"maps"
	"net/http"
	"slices"
	"sync"
	"time"

	"golang.org/x/net/websocket"
)

type event struct {
	Type     string         `json:"type"`
	Sequence uint64         `json:"sequence"`
	State    map[string]any `json:"state,omitempty"`
}

type snapshotStream struct {
	sync.Mutex
	latest  event
	changed chan struct{}
}

// CloneSnapshot recursively deep-copies a JSON-like snapshot map and its nested
// maps and slices so concurrent readers (e.g. reflect.DeepEqual, json.Marshal)
// and UI writers never share mutable container references.
func CloneSnapshot(src map[string]any) map[string]any {
	if src == nil {
		return nil
	}
	dst := make(map[string]any, len(src))
	for k, v := range src {
		dst[k] = cloneSnapshotValue(v)
	}
	return dst
}

func cloneSnapshotValue(v any) any {
	switch x := v.(type) {
	case map[string]any:
		return CloneSnapshot(x)
	case []any:
		if x == nil {
			return nil
		}
		dst := make([]any, len(x))
		for i, item := range x {
			dst[i] = cloneSnapshotValue(item)
		}
		return dst
	case []string:
		return slices.Clone(x)
	case []byte:
		return slices.Clone(x)
	case []int:
		return slices.Clone(x)
	case []float64:
		return slices.Clone(x)
	case []bool:
		return slices.Clone(x)
	case map[string]string:
		return maps.Clone(x)
	case map[string]bool:
		return maps.Clone(x)
	case map[string]int:
		return maps.Clone(x)
	case map[string]float64:
		return maps.Clone(x)
	default:
		return v
	}
}

// Publish receives packets from the native state pump and stores an isolated
// deep copy so WebSocket encoders cannot race with other snapshot consumers.
func (s *Server) Publish(state map[string]any) {
	if state == nil {
		return
	}
	cloned := CloneSnapshot(state)
	s.events.Lock()
	defer s.events.Unlock()
	s.events.latest = event{Type: "snapshot", Sequence: s.events.latest.Sequence + 1, State: cloned}
	close(s.events.changed)
	s.events.changed = make(chan struct{})
}

func (s *Server) stream(w http.ResponseWriter, r *http.Request) {
	select {
	case s.sockets <- struct{}{}:
		defer func() { <-s.sockets }()
	default:
		fail(w, 429, "WebSocket connection limit reached")
		return
	}
	socket := websocket.Server{
		Handshake: func(*websocket.Config, *http.Request) error { return nil }, // ServeHTTP already authenticated.
		Handler: func(conn *websocket.Conn) {
			conn.MaxPayloadBytes = 4096
			readerDone := make(chan struct{})
			_ = conn.SetReadDeadline(time.Time{})
			go func() {
				defer close(readerDone)
				for {
					var ignored []byte
					if err := websocket.Message.Receive(conn, &ignored); err != nil {
						return
					}
				}
			}()
			defer func() { _ = conn.SetDeadline(time.Now()); _ = conn.Close(); <-readerDone }()
			sendEvent := func(e event) bool {
				_ = conn.SetWriteDeadline(time.Now().Add(3 * time.Second))
				payload, err := json.Marshal(e)
				return err == nil && websocket.Message.Send(conn, string(payload)) == nil
			}

			heartbeat := time.NewTicker(15 * time.Second)
			defer heartbeat.Stop()
			var last uint64
			for {
				s.events.Lock()
				latest, changed := s.events.latest, s.events.changed
				s.events.Unlock()
				if latest.Sequence != last {
					if !sendEvent(latest) {
						return
					}
					last = latest.Sequence
				}
				select {
				case <-s.done:
					return
				case <-readerDone:
					return
				case <-changed:
				case <-heartbeat.C:
					if !sendEvent(event{Type: "heartbeat", Sequence: last}) {
						return
					}
				}
			}
		},
	}
	socket.ServeHTTP(w, r)
}
