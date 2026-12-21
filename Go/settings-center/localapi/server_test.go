package localapi

import (
	"bufio"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"testing"
	"time"
)

func TestRoutingAuthenticationAndNativeResponses(t *testing.T) {
	s := &Server{address: "127.0.0.1:12345", token: "test-key", commands: make(chan struct{}, 1)}
	var called string
	s.bridge = func(command string, value any) (map[string]any, error) {
		called = command
		return map[string]any{"success": command != "todoDelete", "message": "invalid todo"}, nil
	}
	request := func(method, path, body string, headers map[string]string) *httptest.ResponseRecorder {
		r := httptest.NewRequest(method, "http://"+s.address+path, strings.NewReader(body))
		r.Header.Set("Authorization", "bearer "+s.token)
		r.Header.Set("Content-Type", "application/json")
		for k, v := range headers {
			r.Header.Set(k, v)
		}
		w := httptest.NewRecorder()
		s.ServeHTTP(w, r)
		return w
	}
	tests := []struct {
		method, path, body string
		headers            map[string]string
		status             int
		dispatch           string
	}{
		{"GET", "/api/v1/status", "", map[string]string{"Origin": "https://example.com"}, 403, ""},
		{"GET", "/api/v1/status", "", map[string]string{"Authorization": "Bearer wrong"}, 403, ""},
		{"POST", "/api/v1/commands/exit", "null", nil, 404, ""},
		{"POST", "/api/v1/commands/widgetLaunch", `{"id":"poc-launcher"}`, nil, 404, ""},
		{"POST", "/api/v1/display", "[]", nil, 400, ""},
		{"POST", "/api/v1/display", strings.Repeat(" ", maxBody+1), nil, 413, ""},
		{"GET", "/api/v1/display", "", nil, 405, ""},
		{"POST", "/api/v1/display", `{"id":"test","title":"Smoke"}`, nil, 200, "apiDisplaySet"},
		{"POST", "/api/v1/display", `{"id":"test.rich","title":"Build","detail":"3/5","icon":"builtin:rocket","progress":0.6,"link":"https://example.com","options":["Open","Cancel"]}`, nil, 200, "apiDisplaySet"},
		{"DELETE", "/api/v1/display/test", "", nil, 200, "apiDisplayRemove"},
		{"GET", "/api/v1/status", "", nil, 200, "apiDisplayStatus"},
		{"POST", "/api/v1/commands/todoDelete", `{"id":"unknown"}`, nil, 422, "todoDelete"},
	}
	for _, tc := range tests {
		called = ""
		r := request(tc.method, tc.path, tc.body, tc.headers)
		if r.Code != tc.status || called != tc.dispatch {
			t.Errorf("%s %s: status=%d command=%q body=%s", tc.method, tc.path, r.Code, called, r.Body)
		}
	}
}

func TestCapabilitiesAdvertiseDisplayEnhancements(t *testing.T) {
	s := &Server{address: "127.0.0.1:12345", token: "test-key", commands: make(chan struct{}, 1)}
	r := httptest.NewRequest("GET", "http://"+s.address+"/api/v1/capabilities", nil)
	r.Header.Set("Authorization", "Bearer "+s.token)
	w := httptest.NewRecorder()
	s.ServeHTTP(w, r)
	if w.Code != 200 {
		t.Fatalf("capabilities status=%d body=%s", w.Code, w.Body)
	}
	var body struct {
		Display struct {
			Fields  []string       `json:"fields"`
			Options map[string]any `json:"options"`
			Icon    map[string]any `json:"icon"`
		} `json:"display"`
	}
	if err := json.Unmarshal(w.Body.Bytes(), &body); err != nil {
		t.Fatal(err)
	}
	wanted := map[string]bool{"icon": false, "progress": false, "indeterminate": false, "link": false, "options": false}
	for _, field := range body.Display.Fields {
		if _, ok := wanted[field]; ok {
			wanted[field] = true
		}
	}
	for field, seen := range wanted {
		if !seen {
			t.Errorf("capabilities display fields missing %q: %v", field, body.Display.Fields)
		}
	}
	if body.Display.Options["resultField"] != "apiDisplayActions" || body.Display.Icon["formats"] == nil {
		t.Fatalf("unexpected display capabilities: %+v", body.Display)
	}
}

func TestWidgetLaunchBlockedOnPublicLocalAPI(t *testing.T) {
	s := &Server{address: "127.0.0.1:12345", token: "test-key", commands: make(chan struct{}, 1)}
	called := false
	s.bridge = func(command string, value any) (map[string]any, error) {
		called = true
		return map[string]any{"success": true}, nil
	}

	req := httptest.NewRequest("POST", "http://"+s.address+"/api/v1/commands/widgetLaunch", strings.NewReader(`{"id":"poc-launcher"}`))
	req.Header.Set("Authorization", "Bearer "+s.token)
	req.Header.Set("Content-Type", "application/json")
	rec := httptest.NewRecorder()
	s.ServeHTTP(rec, req)
	if rec.Code != http.StatusNotFound {
		t.Fatalf("POST /api/v1/commands/widgetLaunch: status=%d want=404 body=%s", rec.Code, rec.Body.String())
	}
	if called {
		t.Fatalf("bridge was unexpectedly called for widgetLaunch")
	}
	if !strings.Contains(rec.Body.String(), "unknown public command") {
		t.Fatalf("unexpected 404 body: %s", rec.Body.String())
	}

	capReq := httptest.NewRequest("GET", "http://"+s.address+"/api/v1/capabilities", nil)
	capReq.Header.Set("Authorization", "Bearer "+s.token)
	capRec := httptest.NewRecorder()
	s.ServeHTTP(capRec, capReq)
	if capRec.Code != http.StatusOK {
		t.Fatalf("capabilities status=%d body=%s", capRec.Code, capRec.Body.String())
	}
	var caps struct {
		Commands map[string][]string `json:"commands"`
	}
	if err := json.Unmarshal(capRec.Body.Bytes(), &caps); err != nil {
		t.Fatal(err)
	}
	for _, cmd := range caps.Commands["widgets"] {
		if cmd == "widgetLaunch" {
			t.Fatalf("capabilities still advertises widgetLaunch: %v", caps.Commands["widgets"])
		}
	}
}

func TestWebSocketSnapshotAndCleanup(t *testing.T) {
	s, err := Start(t.TempDir(), func(string, any) (map[string]any, error) { return map[string]any{"success": true}, nil })
	if err != nil {
		t.Fatal(err)
	}
	defer s.Close()
	s.Publish(map[string]any{"activeComponent": "music"})
	conn, err := net.DialTimeout("tcp", s.address, 3*time.Second)
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close()
	_ = conn.SetDeadline(time.Now().Add(3 * time.Second))
	_, err = fmt.Fprintf(conn, "GET /api/v1/ws HTTP/1.1\r\nHost: %s\r\nAuthorization: Bearer %s\r\nConnection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n", s.address, s.token)
	if err != nil {
		t.Fatal(err)
	}
	reader := bufio.NewReader(conn)
	response, err := http.ReadResponse(reader, nil)
	if err != nil {
		t.Fatal(err)
	}
	if response.StatusCode != 101 {
		t.Fatal(response.Status)
	}
	for _, component := range []string{"music", "api:demo"} {
		payload, err := readTextFrame(reader)
		if err != nil {
			t.Fatal(err)
		}
		var snapshot event
		if err := json.Unmarshal([]byte(payload), &snapshot); err != nil {
			t.Fatal(err)
		}
		if snapshot.Type != "snapshot" || snapshot.State["activeComponent"] != component {
			t.Fatalf("unexpected message: %s", payload)
		}
		if component == "music" {
			s.Publish(map[string]any{"activeComponent": "api:demo"})
		}
	}
	s.Close()
	if _, err := os.Stat(s.discovery); !os.IsNotExist(err) {
		t.Fatalf("discovery file remains: %v", err)
	}
	if first, err := reader.ReadByte(); err != io.EOF && (err != nil || first&0xf != 8) {
		t.Fatalf("expected closed WebSocket, got byte %d, err %v", first, err)
	}
}

func readTextFrame(reader *bufio.Reader) ([]byte, error) {
	var header [2]byte
	if _, err := io.ReadFull(reader, header[:]); err != nil {
		return nil, err
	}
	if header[0] != 0x81 || header[1]&0x80 != 0 {
		return nil, fmt.Errorf("unexpected frame header: %v", header)
	}
	size := uint64(header[1])
	switch size {
	case 126:
		var n uint16
		if err := binary.Read(reader, binary.BigEndian, &n); err != nil {
			return nil, err
		}
		size = uint64(n)
	case 127:
		if err := binary.Read(reader, binary.BigEndian, &size); err != nil {
			return nil, err
		}
	}
	if size > 1<<20 {
		return nil, fmt.Errorf("unexpected frame length: %d", size)
	}
	b := make([]byte, size)
	_, err := io.ReadFull(reader, b)
	return b, err
}
