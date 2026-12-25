package localapi

import (
	"bytes"
	"net/http"
	"net/http/httptest"
	"net/url"
	"testing"
)

func FuzzLocalAPICommandPayload(f *testing.F) {
	f.Add("update", []byte(`{"key":"SettingsTheme","value":"Dark"}`), "application/json")
	f.Add("ping", []byte(`{}`), "application/json")
	f.Add("exit", []byte(`{}`), "application/json")
	f.Add("../etc/passwd", []byte(`{bad`), "text/plain")
	f.Add("todoSave", []byte{}, "application/json")

	f.Fuzz(func(t *testing.T, cmd string, body []byte, contentType string) {
		if len(cmd) > 128 {
			cmd = cmd[:128]
		}
		if len(body) > maxBody+1024 {
			body = body[:maxBody+1024]
		}
		if len(contentType) > 128 {
			contentType = contentType[:128]
		}

		srv := &Server{
			address:  "127.0.0.1:18080",
			token:    "fuzz-secret-token",
			done:     make(chan struct{}),
			events:   snapshotStream{changed: make(chan struct{})},
			commands: make(chan struct{}, 1),
			sockets:  make(chan struct{}, 8),
			bridge: func(command string, value any) (map[string]any, error) {
				if !publicCommands[command] {
					t.Errorf("bridge invoked with non-public command: %q", command)
				}
				return map[string]any{"success": true}, nil
			},
		}

		req, err := http.NewRequest(http.MethodPost, "http://127.0.0.1:18080/api/v1/commands/"+url.PathEscape(cmd), bytes.NewReader(body))
		if err != nil {
			return
		}
		req.URL.Path = "/api/v1/commands/" + cmd
		req.Host = srv.address
		req.Header.Set("Authorization", "Bearer "+srv.token)
		if contentType != "" {
			req.Header.Set("Content-Type", contentType)
		}
		rec := httptest.NewRecorder()
		srv.ServeHTTP(rec, req)

		if rec.Code < 200 || rec.Code >= 600 {
			t.Fatalf("unexpected HTTP status code: %d", rec.Code)
		}
	})
}
