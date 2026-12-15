package localapi

import (
	"encoding/json"
	"net/http"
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

// Publish receives immutable packets from the existing native state pump.
func (s *Server) Publish(state map[string]any) {
	if state == nil {
		return
	}
	s.events.Lock()
	defer s.events.Unlock()
	s.events.latest = event{Type: "snapshot", Sequence: s.events.latest.Sequence + 1, State: state}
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
