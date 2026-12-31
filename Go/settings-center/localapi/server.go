// Package localapi exposes DotIsle features on an authenticated loopback port.
package localapi

import (
	"context"
	"crypto/rand"
	"crypto/subtle"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"log"
	"mime"
	"net"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"

	"dotisle/settings/diagnostics"
)

const maxBody = 48 << 10

type Bridge func(command string, value any) (map[string]any, error)

type Server struct {
	bridge                    Bridge
	http                      *http.Server
	address, token, discovery string
	dataDir                   string
	done                      chan struct{}
	closeOnce                 sync.Once
	events                    snapshotStream
	commands                  chan struct{}
	sockets                   chan struct{}
	subMu                     sync.Mutex
	subscribers               int
	subObserver               func(bool)
	diagMu                    sync.RWMutex
	diagProvider              func() diagnostics.DiagnosticBundle
}

// SetDiagnosticsProvider registers a callback returning the current redacted
// diagnostic bundle for GET /api/v1/diagnostics and /api/v1/diagnostics/export.
func (s *Server) SetDiagnosticsProvider(fn func() diagnostics.DiagnosticBundle) {
	s.diagMu.Lock()
	s.diagProvider = fn
	s.diagMu.Unlock()
}

func (s *Server) currentDiagnostics() (diagnostics.DiagnosticBundle, bool) {
	s.diagMu.RLock()
	fn := s.diagProvider
	s.diagMu.RUnlock()
	if fn == nil {
		return diagnostics.DiagnosticBundle{}, false
	}
	return fn(), true
}

func Start(data string, bridge Bridge) (*Server, error) {
	listener, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		return nil, err
	}
	var secret [32]byte
	if _, err := rand.Read(secret[:]); err != nil {
		listener.Close()
		return nil, err
	}
	s := &Server{
		bridge: bridge, address: listener.Addr().String(), token: hex.EncodeToString(secret[:]),
		discovery: filepath.Join(data, "api-endpoint.json"), dataDir: data, done: make(chan struct{}),
		events: snapshotStream{changed: make(chan struct{})}, commands: make(chan struct{}, 1), sockets: make(chan struct{}, 8),
	}
	if err := s.writeDiscovery(data); err != nil {
		listener.Close()
		return nil, err
	}
	s.http = &http.Server{Handler: s, ReadHeaderTimeout: 3 * time.Second, ReadTimeout: 5 * time.Second,
		WriteTimeout: 18 * time.Second, IdleTimeout: 30 * time.Second, MaxHeaderBytes: 8192}
	go func() {
		if err := s.http.Serve(listener); !errors.Is(err, http.ErrServerClosed) {
			log.Printf("local API: %v", err)
		}
	}()
	return s, nil
}

func (s *Server) writeDiscovery(data string) error {
	if err := os.MkdirAll(data, 0700); err != nil {
		return err
	}
	tmp, err := createDiscoveryTemp(data)
	if err != nil {
		return err
	}
	defer os.Remove(tmp.Name())
	err = json.NewEncoder(tmp).Encode(map[string]any{"apiVersion": 1, "baseUrl": "http://" + s.address,
		"wsUrl": "ws://" + s.address + "/api/v1/ws", "token": s.token})
	closed := tmp.Close()
	if err != nil {
		return err
	}
	if closed != nil {
		return closed
	}
	return os.Rename(tmp.Name(), s.discovery)

}

func (s *Server) Close() {
	s.closeOnce.Do(func() {
		close(s.done)
		var current struct{ Token string }
		raw, err := os.ReadFile(s.discovery)
		if err == nil && json.Unmarshal(raw, &current) == nil && current.Token == s.token {
			_ = os.Remove(s.discovery)
		}
		ctx, cancel := context.WithTimeout(context.Background(), time.Second)
		defer cancel()
		if s.http.Shutdown(ctx) != nil {
			_ = s.http.Close()
		}
	})
}

func send(w http.ResponseWriter, status int, value any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(status)
	_ = json.NewEncoder(w).Encode(value)
}

func fail(w http.ResponseWriter, status int, message string) {
	send(w, status, map[string]any{"success": false, "error": message})
}

func (s *Server) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("X-Content-Type-Options", "nosniff")
	headers := r.Header.Values("Authorization")
	authorized := false
	if len(headers) == 1 {
		scheme, token, ok := strings.Cut(headers[0], " ")
		authorized = ok && strings.EqualFold(scheme, "Bearer") && subtle.ConstantTimeCompare([]byte(token), []byte(s.token)) == 1
	}
	if r.Host != s.address || len(r.Header.Values("Origin")) != 0 || !authorized {
		fail(w, http.StatusForbidden, "loopback authorization required")
		return
	}
	method := func(allowed string) bool {
		if r.Method == allowed {
			return true
		}
		w.Header().Set("Allow", allowed)
		fail(w, http.StatusMethodNotAllowed, "method not allowed")
		return false
	}
	path := r.URL.Path
	switch {
	case path == "/api/v1/capabilities":
		if !method(http.MethodGet) {
			return
		}
		send(w, 200, map[string]any{"apiVersion": 1, "commands": featureCommands,
			"endpoints": []string{"GET /api/v1/capabilities", "GET /api/v1/status", "GET /api/v1/state", "GET /api/v1/diagnostics", "GET /api/v1/diagnostics/export", "POST /api/v1/diagnostics/export", "POST /api/v1/display", "DELETE /api/v1/display/{id}", "POST /api/v1/commands/{name}", "GET /api/v1/ws"},
			"display": map[string]any{
				"maxItems": 16, "ttlSeconds": []int{1, 3600}, "defaultTtlSeconds": 15,
				"fields":  []string{"id", "title", "detail", "ttlSeconds", "activate", "icon", "progress", "indeterminate", "link", "url", "path", "options", "buttons"},
				"options": map[string]any{"maxOptions": 4, "maxLabelLength": 24, "resultField": "apiDisplayActions"},
				"icon": map[string]any{"formats": []string{"builtin", "file", "data:image/*;base64"}, "maxBase64Chars": 40000,
					"builtin": []string{"check", "success", "info", "warning", "error", "fail", "download", "upload", "music", "bell", "star", "heart", "folder", "file", "link", "play", "pause", "stop", "refresh", "sync", "loading", "settings", "weather", "battery", "calendar", "lock", "mail", "chat", "rocket", "code", "timer", "home"}},
				"progress": map[string]any{"min": 0, "max": 1, "indeterminate": true},
				"link":     map[string]any{"clickToOpen": true, "maxLength": 2048},
			},
			"events":      []string{"snapshot", "heartbeat"},
			"pluginCards": map[string]any{"buttons": true, "maxButtonsPerView": 2, "actionTypes": []string{"command", "event"}, "actionHistoryLimit": 16}})
	case path == "/api/v1/state":
		if method(http.MethodGet) {
			s.call(w, r, "state", nil)
		}
	case path == "/api/v1/status":
		if method(http.MethodGet) {
			s.call(w, r, "apiDisplayStatus", nil)
		}
	case path == "/api/v1/diagnostics":
		if method(http.MethodGet) {
			s.serveDiagnostics(w)
		}
	case path == "/api/v1/diagnostics/export":
		if r.Method == http.MethodGet {
			s.serveDiagnosticsExport(w, r)
		} else if r.Method == http.MethodPost {
			s.serveDiagnosticsExportToFile(w, r)
		} else {
			fail(w, 405, "method not allowed")
		}
	case path == "/api/v1/display":
		if method(http.MethodPost) {
			s.post(w, r, "apiDisplaySet")
		}
	case strings.HasPrefix(path, "/api/v1/display/"):
		if method(http.MethodDelete) {
			rawID := strings.TrimPrefix(path, "/api/v1/display/")
			decodedID, err := url.PathUnescape(rawID)
			if err != nil || decodedID == "" || strings.ContainsAny(decodedID, "/\\") || strings.Contains(decodedID, "..") {
				fail(w, 400, "invalid display id")
				return
			}
			s.call(w, r, "apiDisplayRemove", map[string]string{"id": decodedID})
		}
	case strings.HasPrefix(path, "/api/v1/commands/"):
		if !method(http.MethodPost) {
			return
		}
		name := strings.TrimPrefix(path, "/api/v1/commands/")
		if !publicCommands[name] {
			fail(w, 404, "unknown public command")
			return
		}
		s.post(w, r, name)
	case path == "/api/v1/ws":
		if method(http.MethodGet) {
			s.stream(w, r)
		}
	default:
		fail(w, 404, "unknown endpoint")
	}
}

func (s *Server) post(w http.ResponseWriter, r *http.Request, name string) {
	mediaType, _, _ := mime.ParseMediaType(r.Header.Get("Content-Type"))
	if mediaType != "application/json" {
		fail(w, 415, "application/json required")
		return
	}
	body, err := io.ReadAll(http.MaxBytesReader(w, r.Body, maxBody))
	var tooLarge *http.MaxBytesError
	if errors.As(err, &tooLarge) {
		fail(w, 413, "request body exceeds 48 KiB")
		return
	}
	if err != nil || !json.Valid(body) {
		fail(w, 400, "one JSON value required")
		return
	}
	if name == "apiDisplaySet" && !strings.HasPrefix(strings.TrimSpace(string(body)), "{") {
		fail(w, 400, "display requires a JSON object")
		return
	}
	s.call(w, r, name, json.RawMessage(body))
}

func (s *Server) call(w http.ResponseWriter, r *http.Request, name string, value any) {
	// The native transport uses a single pipe. Keep HTTP requests from queuing behind it.
	select {
	case s.commands <- struct{}{}:
		defer func() { <-s.commands }()
	default:
		w.Header().Set("Retry-After", "1")
		fail(w, 429, "another local API request is in progress")
		return
	}
	if r.Context().Err() != nil {
		return
	}
	reply, err := s.bridge(name, value)
	if err != nil {
		connErr := diagnostics.ClassifyConnError(err, name, "localapi", time.Now())
		send(w, 503, map[string]any{
			"success": false,
			"error":   "native connection unavailable or reply lost",
			"connErr": connErr,
		})
		return
	}
	if reply["success"] != true {
		message, _ := reply["message"].(string)
		if message == "" {
			message = "native command rejected"
		}
		payload := map[string]any{"success": false, "error": message}
		for k, v := range reply {
			if k == "success" || k == "message" || k == "error" || v == nil {
				continue
			}
			if str, ok := v.(string); ok && str == "" {
				continue
			}
			payload[k] = v
		}
		send(w, 422, payload)
		return
	}
	send(w, 200, reply)
}

func (s *Server) serveDiagnostics(w http.ResponseWriter) {
	bundle, ok := s.currentDiagnostics()
	if !ok {
		bundle = diagnostics.BuildBundle(diagnostics.BundleInput{})
	}
	send(w, 200, map[string]any{
		"success":     true,
		"diagnostics": bundle,
	})
}

func (s *Server) serveDiagnosticsExport(w http.ResponseWriter, r *http.Request) {
	bundle, ok := s.currentDiagnostics()
	if !ok {
		bundle = diagnostics.BuildBundle(diagnostics.BundleInput{})
	}
	format := strings.ToLower(strings.TrimSpace(r.URL.Query().Get("format")))
	if format == "" {
		format = "zip"
	}
	switch format {
	case "json":
		raw, err := diagnostics.ExportJSON(bundle)
		if err != nil {
			fail(w, 500, "failed to export diagnostics json")
			return
		}
		w.Header().Set("Content-Type", "application/json; charset=utf-8")
		w.Header().Set("Content-Disposition", `attachment; filename="dotisle-diagnostics.json"`)
		w.WriteHeader(200)
		_, _ = w.Write(raw)
	case "zip":
		raw, err := diagnostics.ExportZIP(bundle)
		if err != nil {
			fail(w, 500, "failed to export diagnostics zip")
			return
		}
		w.Header().Set("Content-Type", "application/zip")
		w.Header().Set("Content-Disposition", `attachment; filename="dotisle-diagnostics.zip"`)
		w.WriteHeader(200)
		_, _ = w.Write(raw)
	default:
		fail(w, 400, "unsupported diagnostics export format (use zip or json)")
	}
}

func (s *Server) serveDiagnosticsExportToFile(w http.ResponseWriter, r *http.Request) {
	bundle, ok := s.currentDiagnostics()
	if !ok {
		bundle = diagnostics.BuildBundle(diagnostics.BundleInput{
			DataDir: s.dataDir,
			Offline: true,
		})
	}
	format := strings.ToLower(strings.TrimSpace(r.URL.Query().Get("format")))
	if format == "" && r.Body != nil {
		var body struct {
			Format string `json:"format"`
		}
		if raw, err := io.ReadAll(io.LimitReader(r.Body, 4096)); err == nil && len(raw) > 0 {
			if json.Unmarshal(raw, &body) == nil {
				format = strings.ToLower(strings.TrimSpace(body.Format))
			}
		}
	}
	if format == "" {
		format = "zip"
	}
	if format != "zip" && format != "json" {
		fail(w, 400, "unsupported diagnostics export format (use zip or json)")
		return
	}
	if strings.TrimSpace(s.dataDir) == "" {
		fail(w, 500, "diagnostics data directory unavailable")
		return
	}
	diagDir := filepath.Join(s.dataDir, "Diagnostics")
	outPath, err := diagnostics.WriteBundleToFile(diagDir, format, bundle)
	if err != nil {
		fail(w, 500, "failed to write offline diagnostics bundle")
		return
	}
	send(w, 200, map[string]any{
		"success":        true,
		"path":           outPath,
		"format":         format,
		"offline":        bundle.Offline,
		"crashDumpCount": len(bundle.CrashDumps),
	})
}
