package localapi

import (
	"encoding/json"
	"maps"
	"net/http"
	"slices"
	"strconv"
	"sync"
	"time"

	"golang.org/x/net/websocket"
)

type event struct {
	Type     string         `json:"type"`
	Sequence uint64         `json:"sequence"`
	State    map[string]any `json:"state,omitempty"`
}

type publishedEvent struct {
	sequence uint64
	payload  string
}

type snapshotStream struct {
	sync.Mutex
	latest  publishedEvent
	changed chan struct{}
}

func marshalSnapshotPayload(seq uint64, stateRaw []byte) string {
	extra := 36
	if len(stateRaw) > 0 {
		extra += len(stateRaw) + 10
	}
	buf := make([]byte, 0, extra)
	buf = append(buf, `{"type":"snapshot","sequence":`...)
	buf = strconv.AppendUint(buf, seq, 10)
	if len(stateRaw) > 0 {
		buf = append(buf, `,"state":`...)
		buf = append(buf, stateRaw...)
	}
	buf = append(buf, '}')
	return string(buf)
}

func marshalHeartbeatPayload(seq uint64) string {
	buf := make([]byte, 0, 48)
	buf = append(buf, `{"type":"heartbeat","sequence":`...)
	buf = strconv.AppendUint(buf, seq, 10)
	buf = append(buf, '}')
	return string(buf)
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

// Publish receives packets from the native state pump, serializes the snapshot
// payload once into an immutable JSON string, and shares it across all WebSocket
// clients so encoders never race with callers or repeat json.Marshal per client.
func (s *Server) Publish(state map[string]any) {
	if state == nil {
		return
	}
	var stateRaw []byte
	if len(state) > 0 {
		var err error
		stateRaw, err = json.Marshal(state)
		if err != nil {
			return
		}
	}
	s.publishEncoded(stateRaw)
}

// PublishRaw wraps already-serialized JSON object bytes from the native pipe
// directly into an immutable snapshot event without deep-copying or re-marshaling.
func (s *Server) PublishRaw(stateRaw []byte) {
	if len(stateRaw) == 0 || !json.Valid(stateRaw) {
		return
	}
	s.publishEncoded(stateRaw)
}

func (s *Server) publishEncoded(stateRaw []byte) {
	s.events.Lock()
	defer s.events.Unlock()
	seq := s.events.latest.sequence + 1
	s.events.latest = publishedEvent{
		sequence: seq,
		payload:  marshalSnapshotPayload(seq, stateRaw),
	}
	if s.events.changed != nil {
		close(s.events.changed)
	}
	s.events.changed = make(chan struct{})
}

// HasSubscribers reports whether at least one WebSocket client is currently connected.
func (s *Server) HasSubscribers() bool {
	s.subMu.Lock()
	defer s.subMu.Unlock()
	return s.subscribers > 0
}

// SetSubscriberObserver registers a callback notified whenever the server
// transitions between zero and non-zero active WebSocket subscribers, and
// invokes it immediately with the current state.
func (s *Server) SetSubscriberObserver(fn func(bool)) {
	s.subMu.Lock()
	s.subObserver = fn
	has := s.subscribers > 0
	s.subMu.Unlock()
	if fn != nil {
		fn(has)
	}
}

func (s *Server) changeSubscribers(delta int) {
	s.subMu.Lock()
	was := s.subscribers > 0
	s.subscribers += delta
	if s.subscribers < 0 {
		s.subscribers = 0
	}
	now := s.subscribers > 0
	observer := s.subObserver
	s.subMu.Unlock()
	if observer != nil && was != now {
		observer(now)
	}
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
			s.changeSubscribers(1)
			defer s.changeSubscribers(-1)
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
			sendText := func(payload string) bool {
				_ = conn.SetWriteDeadline(time.Now().Add(3 * time.Second))
				return websocket.Message.Send(conn, payload) == nil
			}

			heartbeat := time.NewTicker(15 * time.Second)
			defer heartbeat.Stop()
			var last uint64
			for {
				s.events.Lock()
				latest, changed := s.events.latest, s.events.changed
				s.events.Unlock()
				if latest.sequence != last {
					if !sendText(latest.payload) {
						return
					}
					last = latest.sequence
				}
				select {
				case <-s.done:
					return
				case <-readerDone:
					return
				case <-changed:
				case <-heartbeat.C:
					if !sendText(marshalHeartbeatPayload(last)) {
						return
					}
				}
			}
		},
	}
	socket.ServeHTTP(w, r)
}
