package localapi

import (
	"bytes"
	"encoding/json"
	"errors"
	"net/http"
	"strconv"
	"sync"
	"time"

	"dotisle/settings/island"
	"golang.org/x/net/websocket"
)

const (
	snapshotEnvelopePrefix = `{"type":"snapshot","sequence":`
	snapshotEnvelopeState  = `,"state":`
)

type event struct {
	Type     string         `json:"type"`
	Sequence uint64         `json:"sequence"`
	State    map[string]any `json:"state,omitempty"`
}

type snapshot struct {
	event    event
	rawState json.RawMessage
	once     sync.Once
	payload  []byte
	err      error
}

func (s *snapshot) json() ([]byte, error) {
	s.once.Do(func() {
		if len(s.rawState) > 0 {
			trimmed := bytes.TrimSpace(s.rawState)
			if !json.Valid(trimmed) {
				s.err = errors.New("invalid snapshot json")
				return
			}
			buf := make([]byte, 0, len(snapshotEnvelopePrefix)+20+len(snapshotEnvelopeState)+len(trimmed)+1)
			buf = append(buf, snapshotEnvelopePrefix...)
			buf = strconv.AppendUint(buf, s.event.Sequence, 10)
			buf = append(buf, snapshotEnvelopeState...)
			buf = append(buf, trimmed...)
			buf = append(buf, '}')
			s.payload = buf
			return
		}
		raw, err := json.Marshal(s.event)
		if err != nil {
			s.err = err
			return
		}
		s.payload = raw
	})
	return s.payload, s.err
}

type snapshotStream struct {
	sync.Mutex
	latest  *snapshot
	changed chan struct{}
}

// Publish receives immutable packets from the existing native state pump.
func (s *Server) Publish(state map[string]any) {
	if state == nil {
		return
	}
	s.events.Lock()
	defer s.events.Unlock()
	var seq uint64
	if s.events.latest != nil {
		seq = s.events.latest.event.Sequence
	}
	s.events.latest = &snapshot{event: event{Type: "snapshot", Sequence: seq + 1, State: state}}
	close(s.events.changed)
	s.events.changed = make(chan struct{})
}

// PublishRaw publishes an already-serialized JSON state snapshot from the native pipe,
// avoiding reflection re-marshaling on the hot broadcast path.
func (s *Server) PublishRaw(raw json.RawMessage) {
	trimmed := bytes.TrimSpace(raw)
	if len(trimmed) == 0 {
		return
	}
	s.events.Lock()
	defer s.events.Unlock()
	var seq uint64
	if s.events.latest != nil {
		seq = s.events.latest.event.Sequence
	}
	s.events.latest = &snapshot{
		event:    event{Type: "snapshot", Sequence: seq + 1},
		rawState: trimmed,
	}
	close(s.events.changed)
	s.events.changed = make(chan struct{})
}

func (s *Server) stream(w http.ResponseWriter, r *http.Request) {
	select {
	case s.sockets <- struct{}{}:
		island.AddStreamSubscriber()
		defer func() {
			island.RemoveStreamSubscriber()
			<-s.sockets
		}()
	default:
		fail(w, 429, "WebSocket connection limit reached")
		return
	}
	socket := websocket.Server{
		Handshake: func(*websocket.Config, *http.Request) error { return nil }, // ServeHTTP already authenticated.
		Handler: func(conn *websocket.Conn) {
			conn.MaxPayloadBytes = 4096
			conn.PayloadType = websocket.TextFrame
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
			sendPayload := func(payload []byte) bool {
				_ = conn.SetWriteDeadline(time.Now().Add(3 * time.Second))
				_, err := conn.Write(payload)
				return err == nil
			}
			sendEvent := func(e event) bool {
				payload, err := json.Marshal(e)
				return err == nil && sendPayload(payload)
			}

			heartbeat := time.NewTicker(15 * time.Second)
			defer heartbeat.Stop()
			var last uint64
			for {
				s.events.Lock()
				latest, changed := s.events.latest, s.events.changed
				s.events.Unlock()
				if latest != nil && latest.event.Sequence != last {
					payload, err := latest.json()
					if err != nil || !sendPayload(payload) {
						return
					}
					last = latest.event.Sequence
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
