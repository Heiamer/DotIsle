package localapi

import (
	"bytes"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"testing"
)

func TestBatch5Structured422ErrorPassthroughAndDisplayDeleteValidation(t *testing.T) {
	var lastCmd string
	var lastVal any
	srv := &Server{
		address:  "127.0.0.1:9000",
		token:    "test-token",
		commands: make(chan struct{}, 1),
		bridge: func(command string, value any) (map[string]any, error) {
			lastCmd = command
			lastVal = value
			if command == "hotkeyUpdate" {
				return map[string]any{
					"success":               false,
					"message":               "快捷键冲突",
					"errorCode":             "HOTKEY_CONFLICT",
					"conflictHotkeyId":      "toggleVisibility",
					"actionId":              "toggleTier",
					"hresult":               "0x80070581",
					"transactionRolledBack": true,
					"copied":                false,
					"pasted":                false,
				}, nil
			}
			return map[string]any{"success": true}, nil
		},
	}

	// 1. 422 response must preserve structured diagnostic fields
	req := httptest.NewRequest(http.MethodPost, "http://127.0.0.1:9000/api/v1/commands/hotkeyUpdate", bytes.NewBufferString(`{"action":"toggleTier","hotkey":"Ctrl+Alt+F9"}`))
	req.Host = "127.0.0.1:9000"
	req.RemoteAddr = "127.0.0.1:12345"
	req.Header.Set("Authorization", "Bearer test-token")
	req.Header.Set("Content-Type", "application/json")
	rec := httptest.NewRecorder()
	srv.ServeHTTP(rec, req)
	if rec.Code != 422 {
		t.Fatalf("expected HTTP 422, got %d: %s", rec.Code, rec.Body.String())
	}
	var body map[string]any
	if err := json.Unmarshal(rec.Body.Bytes(), &body); err != nil {
		t.Fatalf("unmarshal 422 body: %v", err)
	}
	if body["errorCode"] != "HOTKEY_CONFLICT" ||
		body["conflictHotkeyId"] != "toggleVisibility" ||
		body["actionId"] != "toggleTier" ||
		body["hresult"] != "0x80070581" ||
		body["transactionRolledBack"] != true {
		t.Fatalf("missing structured diagnostic fields in 422 body: %+v", body)
	}

	// 2. DELETE /api/v1/display/{id} decodes valid percent-encoded ID
	req2 := httptest.NewRequest(http.MethodDelete, "http://127.0.0.1:9000/api/v1/display/demo%2Ebuild", nil)
	req2.Host = "127.0.0.1:9000"
	req2.RemoteAddr = "127.0.0.1:12345"
	req2.Header.Set("Authorization", "Bearer test-token")
	rec2 := httptest.NewRecorder()
	srv.ServeHTTP(rec2, req2)
	if rec2.Code != 200 {
		t.Fatalf("expected HTTP 200 for valid encoded display id, got %d: %s", rec2.Code, rec2.Body.String())
	}
	if lastCmd != "apiDisplayRemove" {
		t.Fatalf("expected apiDisplayRemove, got %s", lastCmd)
	}
	if m, ok := lastVal.(map[string]string); !ok || m["id"] != "demo.build" {
		t.Fatalf("expected decoded id 'demo.build', got %#v", lastVal)
	}

	// 3. DELETE /api/v1/display/{id} rejects traversal / slashes / empty / bad escape with HTTP 400
	for _, badPath := range []string{
		"/api/v1/display/",
		"/api/v1/display/..%2Fsecret",
		"/api/v1/display/a%5Cb",
		"/api/v1/display/a..b",
	} {
		r := httptest.NewRequest(http.MethodDelete, "http://127.0.0.1:9000"+badPath, nil)
		r.Host = "127.0.0.1:9000"
		r.RemoteAddr = "127.0.0.1:12345"
		r.Header.Set("Authorization", "Bearer test-token")
		w := httptest.NewRecorder()
		srv.ServeHTTP(w, r)
		if w.Code != 400 {
			t.Fatalf("expected HTTP 400 for %s, got %d: %s", badPath, w.Code, w.Body.String())
		}
	}
	// Invalid percent-escape sequence
	{
		r := httptest.NewRequest(http.MethodDelete, "http://127.0.0.1:9000/api/v1/display/placeholder", nil)
		r.URL.RawPath = "/api/v1/display/%ZZ"
		r.URL.Path = "/api/v1/display/%ZZ"
		r.Host = "127.0.0.1:9000"
		r.RemoteAddr = "127.0.0.1:12345"
		r.Header.Set("Authorization", "Bearer test-token")
		w := httptest.NewRecorder()
		srv.ServeHTTP(w, r)
		if w.Code != 400 {
			t.Fatalf("expected HTTP 400 for invalid escape %%ZZ, got %d: %s", w.Code, w.Body.String())
		}
	}
}
