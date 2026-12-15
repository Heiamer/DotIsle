package api

import (
	"bytes"
	"context"
	"crypto/rand"
	"crypto/subtle"
	"encoding/base64"
	"encoding/json"
	"errors"
	"io"
	"log"
	"mime"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"sync"
	"time"
	"unicode"
	"unicode/utf8"
)

const (
	loopback       = "127.0.0.1"
	discoveryFile  = "api-endpoint.json"
	maxItems       = 4
	maxBodyBytes   = 8 << 10
	maxCommandBody = 256 << 10
	maxIDRunes     = 64
	maxTitleRunes  = 80
	maxDetailRunes = 160
	pluginID       = "dotisle.local-api-display"

	defaultBridgeTimeout = 3 * time.Second
	pluginSyncTimeout    = 5 * time.Second
)

var bridgeTimeout = defaultBridgeTimeout

var publicCommands = []string{
	"aiQuotaConfigure", "aiQuotaRefresh", "aiQuotaSourceAdd", "aiQuotaSourceRemove", "aiQuotaSourceTrigger",
	"appRuleAction", "appRuleClearUsage", "appRuleSave", "clearError", "collapse", "collectLogs", "devicePreview",
	"deviceSoundPreview", "dismissNotice", "expand", "extensionSetEnabled", "favorite", "focusResume",
	"focusResumeDismiss", "foregroundInfo", "gesturePractice", "historyClear", "historyOpen", "hydrationRecord",
	"islandCycle", "islandPreview", "islandSelect", "mailOtp", "media", "musicLayoutPreview",
	"neteaseEnableSilent", "notificationPreview", "notificationSourceIcon", "osdPreview", "pageSeen",
	"pendingActionSeen", "playbackProgressPreview", "practiceClickCollapse", "practiceClickExpand",
	"practiceHoverCollapse", "practiceHoverExpand", "pluginEnable", "pluginInstall", "pluginRemove",
	"quickReminderCommit", "quickReminderPreview",
	"reminderPluginConfigure", "resetAppearance", "resetBuiltinSounds", "resetMotion", "resetSettingsColors",
	"settings", "settingsFocus", "soundPreview", "soundSelect", "state", "synchronize", "timerAction",
	"timerCreate", "timerWorkflowEdit", "toggleAutoStart", "toggleMicMute", "toggleNotifications",
	"toggleVisibility", "todoComplete", "todoDelete", "todoRestore", "todoSave", "todoSnooze",
	"todos",
	"update", "updateApply", "updateCancel", "updateChannel", "updateCheck", "updateDownload", "updateInstall",
	"updatePersistent", "updateReview", "updateSource", "weatherLocate", "weatherRefresh", "weatherSetCity",
	"wechatWarningCancel", "wechatWarningConfirm", "wechatWarningOpen", "widgetAdd", "widgetLaunch", "widgetRemove",
	"widgetUpdate", "widgetVolume", "workflowTemplateDelete", "workflowTemplateSave", "overviewWidgetRemove",
	"overviewWidgetSet", "checkUpdate",
}

type RequestFunc func(command string, value any) (map[string]any, error)

// ContextRequestFunc is a bridge that honors cancellation and deadlines. The
// native island pipe uses this so HTTP timeouts stop waiting instead of holding
// a request handler for the full retry budget.
type ContextRequestFunc func(ctx context.Context, command string, value any) (map[string]any, error)

type DisplayItem struct {
	ID        string    `json:"id"`
	Title     string    `json:"title"`
	Detail    string    `json:"detail,omitempty"`
	UpdatedAt time.Time `json:"updatedAt"`
}

type Service struct {
	opMu       sync.Mutex
	mu         sync.RWMutex
	items      []DisplayItem
	dataDir    string
	plugin     string
	bridge     RequestFunc
	bridgeCtx  ContextRequestFunc
	bridgeLock chan struct{}
	token      string

	hub            *eventHub
	ctx            context.Context
	cancel         context.CancelFunc
	shutdownOnce   sync.Once
	stateMu        sync.Mutex
	lastState      map[string]any
	lastNormalized map[string]any
	server         *http.Server
}

type endpointInfo struct {
	APIVersion int    `json:"apiVersion"`
	Address    string `json:"address"`
	BaseURL    string `json:"baseUrl"`
	Token      string `json:"token"`
}

var (
	serverServices     sync.Map
	fallbackBridgeLock = func() chan struct{} {
		lock := make(chan struct{}, 1)
		lock <- struct{}{}
		return lock
	}()
)

func New(dataDir string, bridge RequestFunc) (*Service, error) {
	service, err := newService(dataDir, nil, context.Background())
	if err != nil {
		return nil, err
	}
	service.bridge = bridge
	return service, nil
}

func NewContext(dataDir string, bridge ContextRequestFunc) (*Service, error) {
	return newService(dataDir, bridge, context.Background())
}

func newService(dataDir string, bridge ContextRequestFunc, parent context.Context) (*Service, error) {
	absolute, err := filepath.Abs(dataDir)
	if err != nil {
		return nil, err
	}
	if parent == nil {
		parent = context.Background()
	}
	ctx, cancel := context.WithCancel(parent)
	lock := make(chan struct{}, 1)
	lock <- struct{}{}
	s := &Service{
		dataDir:    absolute,
		plugin:     filepath.Join(absolute, "api-display-plugin"),
		bridgeCtx:  bridge,
		bridgeLock: lock,
		items:      []DisplayItem{},
		hub:        newEventHub(),
		ctx:        ctx,
		cancel:     cancel,
	}
	s.loadDisplay()
	return s, nil
}

func Start(dataDir string, bridge RequestFunc) (*http.Server, error) {
	service, err := New(dataDir, bridge)
	if err != nil {
		return nil, err
	}
	server, err := startService(service)
	if err != nil {
		service.cleanup()
		return nil, err
	}
	return server, nil
}

func StartContext(ctx context.Context, dataDir string, bridge ContextRequestFunc) (*http.Server, *Service, error) {
	service, err := newService(dataDir, bridge, ctx)
	if err != nil {
		return nil, nil, err
	}
	server, err := startService(service)
	if err != nil {
		service.cleanup()
		return nil, nil, err
	}
	return server, service, nil
}

func startService(service *Service) (*http.Server, error) {
	if err := os.MkdirAll(service.dataDir, 0700); err != nil {
		return nil, err
	}
	discoveryPath := filepath.Join(service.dataDir, discoveryFile)
	if err := os.Remove(discoveryPath); err != nil && !errors.Is(err, os.ErrNotExist) {
		return nil, err
	}
	token := make([]byte, 32)
	if _, err := rand.Read(token); err != nil {
		return nil, err
	}
	service.token = base64.RawURLEncoding.EncodeToString(token)
	listener, err := net.Listen("tcp4", net.JoinHostPort(loopback, "0"))
	if err != nil {
		return nil, err
	}
	address := listener.Addr().String()
	if err := writeJSONAtomic(discoveryPath, endpointInfo{
		APIVersion: 1,
		Address:    address,
		BaseURL:    "http://" + address,
		Token:      service.token,
	}); err != nil {
		_ = listener.Close()
		return nil, err
	}
	server := &http.Server{
		Handler:           service,
		Addr:              address,
		ReadHeaderTimeout: 3 * time.Second,
		ReadTimeout:       5 * time.Second,
		WriteTimeout:      15 * time.Second,
		IdleTimeout:       30 * time.Second,
	}
	service.server = server
	serverServices.Store(server, service)
	server.RegisterOnShutdown(service.cleanup)
	go service.watchState()
	go func() {
		err := server.Serve(listener)
		if err != nil && !errors.Is(err, http.ErrServerClosed) {
			log.Printf("local API server: %v", err)
		}
		serverServices.Delete(server)
		service.cleanup()
	}()
	return server, nil
}

// Shutdown gracefully stops an API server created by Start/StartContext and
// removes its discovery file. It is safe to call more than once.
func Shutdown(ctx context.Context, server *http.Server) error {
	if server == nil {
		return nil
	}
	if ctx == nil {
		ctx = context.Background()
	}
	var service *Service
	if value, ok := serverServices.Load(server); ok {
		service, _ = value.(*Service)
	}
	if service != nil && service.cancel != nil {
		service.cancel()
	}
	err := server.Shutdown(ctx)
	if err != nil {
		_ = server.Close()
	}
	if service != nil {
		service.cleanup()
	}
	return err
}

func (s *Service) Shutdown(ctx context.Context) error {
	if s.server != nil {
		return Shutdown(ctx, s.server)
	}
	s.cleanup()
	return nil
}

func (s *Service) Close() error {
	s.cleanup()
	if s.server != nil {
		return s.server.Close()
	}
	return nil
}

func (s *Service) cleanup() {
	if s == nil {
		return
	}
	s.shutdownOnce.Do(func() {
		if s.cancel != nil {
			s.cancel()
		}
		if s.hub != nil {
			s.hub.close()
		}
		s.removeDiscovery()
	})
}

func (s *Service) removeDiscovery() {
	if s.dataDir == "" || s.token == "" {
		return
	}
	path := filepath.Join(s.dataDir, discoveryFile)
	raw, err := os.ReadFile(path)
	if err != nil {
		return
	}
	var info endpointInfo
	if json.Unmarshal(raw, &info) == nil && info.Token != s.token {
		return
	}
	_ = os.Remove(path)
}

func (s *Service) watchState() {
	s.pollState()
	ticker := time.NewTicker(statePollInterval)
	defer ticker.Stop()
	for {
		select {
		case <-s.ctx.Done():
			return
		case <-ticker.C:
			s.pollState()
		}
	}
}

func (s *Service) pollState() {
	if s.ctx == nil || s.ctx.Err() != nil {
		return
	}
	state, err := s.callBridge(s.ctx, "state", nil)
	if err == nil {
		s.observeState(state)
	}
}

func (s *Service) loadDisplay() {
	path := filepath.Join(s.dataDir, "api-display.json")
	info, err := os.Stat(path)
	if errors.Is(err, os.ErrNotExist) {
		s.items = []DisplayItem{}
		return
	}
	if err != nil || info.IsDir() || info.Size() > maxBodyBytes {
		s.resetDisplay(path, "display data is unreadable or exceeds the size limit")
		return
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		s.resetDisplay(path, "display data could not be read")
		return
	}
	trimmed := bytes.TrimSpace(raw)
	if len(trimmed) == 0 || trimmed[0] != '[' {
		s.resetDisplay(path, "display data is not a JSON array")
		return
	}
	var loaded []DisplayItem
	if err := json.Unmarshal(trimmed, &loaded); err != nil {
		s.resetDisplay(path, "display data is not valid JSON")
		return
	}
	if len(loaded) > maxItems {
		s.resetDisplay(path, "display data exceeds the item limit")
		return
	}
	seen := make(map[string]bool, len(loaded))
	normalized := make([]DisplayItem, 0, len(loaded))
	for _, item := range loaded {
		item.ID = strings.TrimSpace(item.ID)
		item.Title = cleanText(item.Title)
		item.Detail = cleanText(item.Detail)
		if !validID(item.ID) || item.Title == "" ||
			utf8.RuneCountInString(item.Title) > maxTitleRunes ||
			utf8.RuneCountInString(item.Detail) > maxDetailRunes ||
			seen[item.ID] {
			s.resetDisplay(path, "display data contains an invalid or duplicate item")
			return
		}
		seen[item.ID] = true
		if item.UpdatedAt.IsZero() {
			item.UpdatedAt = time.Now().UTC()
		}
		normalized = append(normalized, item)
	}
	s.items = normalized
	canonical, err := json.Marshal(normalized)
	if err == nil && !bytes.Equal(trimmed, canonical) {
		if err := writeBytesAtomic(path, canonical); err != nil {
			log.Printf("local API display data normalization failed: %v", err)
		}
	}
}

func (s *Service) resetDisplay(path, reason string) {
	log.Printf("local API display data reset: %s", reason)
	quarantine := path + ".invalid"
	_ = os.RemoveAll(quarantine)
	if err := os.Rename(path, quarantine); err != nil && !errors.Is(err, os.ErrNotExist) {
		_ = os.RemoveAll(path)
	}
	s.items = []DisplayItem{}
	if err := os.MkdirAll(s.dataDir, 0700); err == nil {
		_ = writeBytesAtomic(path, []byte("[]"))
	}
	if info, err := os.Stat(s.plugin); err == nil && info.IsDir() {
		_ = s.saveItemsAndPlugin([]DisplayItem{})
	}
}

func (s *Service) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("X-Content-Type-Options", "nosniff")
	if !loopbackHost(r.Host) || len(r.Header.Values("Origin")) != 0 || !s.authorized(r) {
		writeError(w, http.StatusForbidden, "local API authorization required")
		return
	}

	switch {
	case r.URL.Path == "/api/v1/state":
		if r.Method != http.MethodGet {
			methodNotAllowed(w, http.MethodGet)
			return
		}
		s.getNativeState(w, r)
	case strings.HasPrefix(r.URL.Path, "/api/v1/commands/"):
		if r.Method != http.MethodPost {
			methodNotAllowed(w, http.MethodPost)
			return
		}
		s.postCommand(w, r)
	case r.URL.Path == "/api/v1/display":
		if r.Method != http.MethodPost {
			methodNotAllowed(w, http.MethodPost)
			return
		}
		s.postDisplay(w, r)
	case strings.HasPrefix(r.URL.Path, "/api/v1/display/"):
		if r.Method != http.MethodDelete {
			methodNotAllowed(w, http.MethodDelete)
			return
		}
		s.deleteDisplay(w, r)
	case r.URL.Path == "/api/v1/status":
		if r.Method != http.MethodGet {
			methodNotAllowed(w, http.MethodGet)
			return
		}
		s.getStatus(w)
	case r.URL.Path == "/api/v1/capabilities":
		if r.Method != http.MethodGet {
			methodNotAllowed(w, http.MethodGet)
			return
		}
		s.getCapabilities(w)
	case r.URL.Path == "/api/v1/ws":
		if r.Method != http.MethodGet {
			methodNotAllowed(w, http.MethodGet)
			return
		}
		s.serveWebSocket(w, r)
	default:
		writeError(w, http.StatusNotFound, "endpoint not found")
	}
}

func (s *Service) getCapabilities(w http.ResponseWriter) {
	writeJSON(w, http.StatusOK, map[string]any{
		"apiVersion": 1,
		"endpoints": []string{
			"GET /api/v1/state", "POST /api/v1/commands/{command}",
			"POST /api/v1/display", "DELETE /api/v1/display/{id}",
			"GET /api/v1/status", "GET /api/v1/capabilities",
			"GET /api/v1/ws",
		},
		"commands": publicCommands,
		"reservedCommands": []string{
			"exit", "prepareUpdateExit", "restart", "ping", "heartbeat",
		},
		"display": map[string]any{
			"fields":         []string{"id", "title", "detail", "updatedAt"},
			"requestFields":  []string{"id", "title", "detail"},
			"responseFields": []string{"id", "title", "detail", "updatedAt"},
			"maxItems":       maxItems,
			"limits": map[string]int{
				"idCharacters":     maxIDRunes,
				"titleCharacters":  maxTitleRunes,
				"detailCharacters": maxDetailRunes,
				"requestBytes":     maxBodyBytes,
			},
		},
		"websocket": map[string]any{
			"path":   "/api/v1/ws",
			"events": eventNames,
			"hello":  "sent immediately after the authenticated WebSocket upgrade",
		},
	})
}

func (s *Service) authorized(r *http.Request) bool {
	if s.token == "" {
		return false
	}
	headers := r.Header.Values("Authorization")
	if len(headers) != 1 {
		return false
	}
	scheme, token, ok := strings.Cut(headers[0], " ")
	if !ok || !strings.EqualFold(scheme, "Bearer") || token == "" {
		return false
	}
	return subtle.ConstantTimeCompare([]byte(token), []byte(s.token)) == 1
}

func (s *Service) callBridge(ctx context.Context, command string, value any) (map[string]any, error) {
	if s.bridgeCtx == nil && s.bridge == nil {
		return nil, errors.New("native island is unavailable")
	}
	if ctx == nil {
		ctx = context.Background()
	}
	callCtx, cancel := context.WithTimeout(ctx, bridgeTimeout)
	defer cancel()
	lock := s.bridgeLock
	if lock == nil {
		lock = fallbackBridgeLock
	}
	select {
	case <-callCtx.Done():
		return nil, callCtx.Err()
	case <-lock:
	}
	type result struct {
		reply map[string]any
		err   error
	}
	done := make(chan result, 1)
	go func() {
		defer func() { lock <- struct{}{} }()
		var reply map[string]any
		var err error
		if s.bridgeCtx != nil {
			reply, err = s.bridgeCtx(callCtx, command, value)
		} else {
			reply, err = s.bridge(command, value)
		}
		done <- result{reply: reply, err: err}
	}()
	select {
	case outcome := <-done:
		return outcome.reply, outcome.err
	case <-callCtx.Done():
		return nil, callCtx.Err()
	}
}

func (s *Service) getNativeState(w http.ResponseWriter, r *http.Request) {
	state, err := s.callBridge(r.Context(), "state", nil)
	if err != nil {
		writeError(w, http.StatusServiceUnavailable, "native island is unavailable")
		return
	}
	s.observeState(state)
	writeJSON(w, http.StatusOK, state)
}

func readBody(w http.ResponseWriter, r *http.Request, limit int64) ([]byte, int, string) {
	if r.ContentLength > limit {
		return nil, http.StatusRequestEntityTooLarge, "request body exceeds the size limit"
	}
	body := r.Body
	if body == nil {
		body = http.NoBody
	}
	raw, err := io.ReadAll(http.MaxBytesReader(w, body, limit))
	if err != nil {
		var maxBytesError *http.MaxBytesError
		if errors.As(err, &maxBytesError) {
			return nil, http.StatusRequestEntityTooLarge, "request body exceeds the size limit"
		}
		return nil, http.StatusBadRequest, "could not read request body"
	}
	return raw, 0, ""
}

func (s *Service) postCommand(w http.ResponseWriter, r *http.Request) {
	command := strings.TrimPrefix(r.URL.Path, "/api/v1/commands/")
	if strings.Contains(command, "/") || !slices.Contains(publicCommands, command) {
		writeError(w, http.StatusNotFound, "command is not exposed")
		return
	}
	mediaType, _, err := mime.ParseMediaType(r.Header.Get("Content-Type"))
	if err != nil || mediaType != "application/json" {
		writeError(w, http.StatusUnsupportedMediaType, "Content-Type must be application/json")
		return
	}
	raw, status, message := readBody(w, r, maxCommandBody)
	if status != 0 {
		writeError(w, status, message)
		return
	}
	decoder := json.NewDecoder(bytes.NewReader(raw))
	var value any
	if err := decoder.Decode(&value); err != nil {
		writeError(w, http.StatusBadRequest, "invalid JSON command value")
		return
	}
	if err := decoder.Decode(new(any)); !errors.Is(err, io.EOF) {
		writeError(w, http.StatusBadRequest, "request must contain one JSON value")
		return
	}
	reply, err := s.callBridge(r.Context(), command, value)
	if err != nil {
		s.publishEvent("command", map[string]any{
			"command": command,
			"success": false,
			"error":   "native command failed",
		}, nil)
		writeError(w, http.StatusServiceUnavailable, "native command failed")
		return
	}
	success := reply["success"] != false
	s.publishEvent("command", map[string]any{
		"command": command,
		"success": success,
		"reply":   reply,
	}, nil)
	status = http.StatusOK
	if !success {
		status = http.StatusUnprocessableEntity
	}
	writeJSON(w, status, reply)
}

func (s *Service) postDisplay(w http.ResponseWriter, r *http.Request) {
	mediaType, _, err := mime.ParseMediaType(r.Header.Get("Content-Type"))
	if err != nil || mediaType != "application/json" {
		writeError(w, http.StatusUnsupportedMediaType, "Content-Type must be application/json")
		return
	}
	raw, status, message := readBody(w, r, maxBodyBytes)
	if status != 0 {
		writeError(w, status, message)
		return
	}
	decoder := json.NewDecoder(bytes.NewReader(raw))
	decoder.DisallowUnknownFields()
	var item struct {
		ID     string `json:"id"`
		Title  string `json:"title"`
		Detail string `json:"detail"`
	}
	if err := decoder.Decode(&item); err != nil {
		writeError(w, http.StatusBadRequest, "invalid JSON display item")
		return
	}
	if err := decoder.Decode(new(any)); !errors.Is(err, io.EOF) {
		writeError(w, http.StatusBadRequest, "request must contain one JSON object")
		return
	}
	item.ID = strings.TrimSpace(item.ID)
	item.Title = cleanText(item.Title)
	item.Detail = cleanText(item.Detail)
	if !validID(item.ID) || item.Title == "" || utf8.RuneCountInString(item.Title) > maxTitleRunes ||
		utf8.RuneCountInString(item.Detail) > maxDetailRunes {
		writeError(w, http.StatusBadRequest, "id, title, or detail is invalid or too long")
		return
	}
	display := DisplayItem{ID: item.ID, Title: item.Title, Detail: item.Detail, UpdatedAt: time.Now().UTC()}

	s.opMu.Lock()
	defer s.opMu.Unlock()
	s.mu.RLock()
	current := append([]DisplayItem{}, s.items...)
	s.mu.RUnlock()
	index := -1
	for i := range current {
		if current[i].ID == display.ID {
			index = i
			break
		}
	}
	if index < 0 && len(current) >= maxItems {
		writeError(w, http.StatusConflict, "the display item limit has been reached")
		return
	}
	candidate := append([]DisplayItem{}, current...)
	if index < 0 {
		candidate = append(candidate, display)
	} else {
		candidate[index] = display
	}
	if mutationStatus, mutationMessage := s.persistAndSyncDisplay(r.Context(), candidate, true); mutationStatus != 0 {
		writeError(w, mutationStatus, mutationMessage)
		return
	}
	s.mu.Lock()
	s.items = candidate
	s.mu.Unlock()
	s.publishEvent("display", map[string]any{
		"action": "upsert",
		"item":   display,
		"items":  candidate,
	}, nil)
	s.publishEvent("plugins", map[string]any{
		"action":    "sync",
		"pluginId":  pluginID,
		"itemCount": len(candidate),
	}, nil)
	writeJSON(w, http.StatusOK, map[string]any{"success": true, "item": display})
}

func DiscoveryPath(dataDir string) string {
	return filepath.Join(dataDir, discoveryFile)
}

func (s *Service) deleteDisplay(w http.ResponseWriter, r *http.Request) {
	id := strings.TrimPrefix(r.URL.Path, "/api/v1/display/")
	if strings.Contains(id, "/") || !validID(id) {
		writeError(w, http.StatusBadRequest, "invalid display item id")
		return
	}
	s.opMu.Lock()
	defer s.opMu.Unlock()
	s.mu.RLock()
	current := append([]DisplayItem{}, s.items...)
	s.mu.RUnlock()
	index := -1
	for i := range current {
		if current[i].ID == id {
			index = i
			break
		}
	}
	if index < 0 {
		writeError(w, http.StatusNotFound, "display item not found")
		return
	}
	candidate := append([]DisplayItem{}, current[:index]...)
	candidate = append(candidate, current[index+1:]...)
	if mutationStatus, mutationMessage := s.persistAndSyncDisplay(r.Context(), candidate, len(candidate) == 0); mutationStatus != 0 {
		writeError(w, mutationStatus, mutationMessage)
		return
	}
	s.mu.Lock()
	s.items = candidate
	s.mu.Unlock()
	s.publishEvent("display", map[string]any{
		"action": "delete",
		"id":     id,
		"items":  candidate,
	}, nil)
	s.publishEvent("plugins", map[string]any{
		"action":    "sync",
		"pluginId":  pluginID,
		"itemCount": len(candidate),
	}, nil)
	writeJSON(w, http.StatusOK, map[string]any{"success": true, "id": id})
}

func (s *Service) getStatus(w http.ResponseWriter) {
	s.mu.RLock()
	items := append([]DisplayItem{}, s.items...)
	s.mu.RUnlock()
	writeJSON(w, http.StatusOK, map[string]any{"items": items, "count": len(items), "maxItems": maxItems})
}

// persistAndSyncDisplay writes the candidate display/plugin files, then syncs
// the native plugin. Memory is not committed here. If either persistence or the
// native sync fails, files are restored to their previous contents so a retry
// starts from the same observable state and leaves no partial plugin residue.
func (s *Service) persistAndSyncDisplay(ctx context.Context, candidate []DisplayItem, syncPlugin bool) (int, string) {
	backups, err := s.backupDisplayFiles()
	if err != nil {
		return http.StatusInternalServerError, "could not save display item"
	}
	rollback := func() { s.restoreDisplayFiles(backups) }
	if err := s.saveItemsAndPlugin(candidate); err != nil {
		rollback()
		return http.StatusInternalServerError, "could not save display item"
	}
	if syncPlugin {
		syncCtx, cancel := context.WithTimeout(ctx, pluginSyncTimeout)
		defer cancel()
		if len(candidate) == 0 {
			err = s.removePlugin(syncCtx)
		} else {
			err = s.ensurePlugin(syncCtx)
		}
		if err != nil {
			rollback()
			if len(candidate) == 0 {
				return http.StatusServiceUnavailable, "could not remove the display plugin from DotIsle"
			}
			return http.StatusServiceUnavailable, "could not connect the display plugin to DotIsle"
		}
	}
	return 0, ""
}

type fileBackup struct {
	path   string
	data   []byte
	exists bool
}

func (s *Service) backupDisplayFiles() ([]fileBackup, error) {
	paths := []string{
		filepath.Join(s.dataDir, "api-display.json"),
		filepath.Join(s.plugin, "manifest.json"),
		filepath.Join(s.plugin, "state.json"),
	}
	backups := make([]fileBackup, 0, len(paths))
	for _, path := range paths {
		data, err := os.ReadFile(path)
		if errors.Is(err, os.ErrNotExist) {
			backups = append(backups, fileBackup{path: path})
			continue
		}
		if err != nil {
			return nil, err
		}
		backups = append(backups, fileBackup{path: path, data: data, exists: true})
	}
	return backups, nil
}

func (s *Service) restoreDisplayFiles(backups []fileBackup) {
	for _, backup := range backups {
		if backup.exists {
			if err := writeBytesAtomic(backup.path, backup.data); err != nil {
				log.Printf("local API display rollback failed: %v", err)
			}
		} else if err := os.Remove(backup.path); err != nil && !errors.Is(err, os.ErrNotExist) {
			log.Printf("local API display rollback failed: %v", err)
		}
	}
	// Only removes the plugin directory when it is empty after rollback.
	if info, err := os.Stat(s.plugin); err == nil && info.IsDir() {
		_ = os.Remove(s.plugin)
	}
}

func (s *Service) saveItemsAndPlugin(items []DisplayItem) error {
	if err := os.MkdirAll(s.dataDir, 0700); err != nil {
		return err
	}
	if err := writeJSONAtomic(filepath.Join(s.dataDir, "api-display.json"), items); err != nil {
		return err
	}
	if len(items) == 0 {
		return s.removeManagedPluginFiles()
	}
	if err := os.MkdirAll(s.plugin, 0700); err != nil {
		return err
	}
	blocks := make([]map[string]string, 0, len(items)*2)
	state := make(map[string]string, len(items)*2)
	for i, item := range items {
		titleKey := "item" + strconv.Itoa(i) + "Title"
		detailKey := "item" + strconv.Itoa(i) + "Detail"
		blocks = append(blocks, map[string]string{"kind": "text", "bind": titleKey})
		state[titleKey] = item.Title
		if item.Detail != "" {
			blocks = append(blocks, map[string]string{"kind": "text", "bind": detailKey})
			state[detailKey] = item.Detail
		}
	}
	manifest := map[string]any{
		"apiVersion":  1,
		"id":          pluginID,
		"name":        "Local HTTP API",
		"version":     "1.0.0",
		"description": "Items published through the DotIsle local HTTP API.",
		"views":       map[string]any{"island": blocks},
	}
	if err := writeJSONAtomic(filepath.Join(s.plugin, "manifest.json"), manifest); err != nil {
		return err
	}
	return writeJSONAtomic(filepath.Join(s.plugin, "state.json"), state)
}

// removeManagedPluginFiles clears the API-owned plugin directory once no
// display items remain. The directory is reserved for pluginID, but a manifest
// belonging to another plugin is left untouched so a user's own plugin folder is
// never deleted, and the directory itself is only removed when empty.
func (s *Service) removeManagedPluginFiles() error {
	entries, err := os.ReadDir(s.plugin)
	if errors.Is(err, os.ErrNotExist) {
		return nil
	}
	if err != nil {
		return err
	}
	manifestPath := filepath.Join(s.plugin, "manifest.json")
	if raw, readErr := os.ReadFile(manifestPath); readErr == nil {
		var manifest map[string]any
		if json.Unmarshal(raw, &manifest) == nil {
			if id, _ := manifest["id"].(string); id != "" && id != pluginID {
				return nil
			}
		}
	} else if !errors.Is(readErr, os.ErrNotExist) {
		return readErr
	}
	for _, name := range []string{"manifest.json", "state.json"} {
		if err := os.Remove(filepath.Join(s.plugin, name)); err != nil && !errors.Is(err, os.ErrNotExist) {
			return err
		}
	}
	for _, entry := range entries {
		name := entry.Name()
		if strings.HasPrefix(name, ".api-") && strings.HasSuffix(name, ".tmp") {
			if err := os.Remove(filepath.Join(s.plugin, name)); err != nil && !errors.Is(err, os.ErrNotExist) {
				return err
			}
		}
	}
	_ = os.Remove(s.plugin)
	return nil
}

func (s *Service) ensurePlugin(ctx context.Context) error {
	if s.bridgeCtx == nil && s.bridge == nil {
		return errors.New("native bridge is unavailable")
	}
	state, err := s.callBridge(ctx, "state", nil)
	if err != nil {
		return err
	}
	if plugin := findPlugin(state, pluginID); plugin != nil {
		if plugin["enabled"] != true {
			reply, err := s.callBridge(ctx, "pluginEnable", map[string]any{"id": pluginID, "enabled": true})
			if err != nil {
				return err
			}
			if reply["success"] != true {
				return errors.New("plugin could not be enabled")
			}
		}
		return nil
	}
	reply, err := s.callBridge(ctx, "pluginInstall", map[string]any{"path": s.plugin})
	if err != nil {
		return err
	}
	if reply["success"] != true {
		return errors.New("plugin installation was rejected")
	}
	return nil
}

func (s *Service) removePlugin(ctx context.Context) error {
	if s.bridgeCtx == nil && s.bridge == nil {
		return errors.New("native bridge is unavailable")
	}
	state, err := s.callBridge(ctx, "state", nil)
	if err != nil {
		return err
	}
	if findPlugin(state, pluginID) == nil {
		return nil
	}
	reply, err := s.callBridge(ctx, "pluginRemove", map[string]any{"id": pluginID})
	if err != nil {
		return err
	}
	if reply["success"] != true {
		return errors.New("plugin removal was rejected")
	}
	return nil
}

func findPlugin(state map[string]any, id string) map[string]any {
	plugins, _ := state["plugins"].([]any)
	for _, raw := range plugins {
		plugin, _ := raw.(map[string]any)
		if plugin["id"] == id {
			return plugin
		}
	}
	return nil
}

func writeBytesAtomic(path string, raw []byte) error {
	dir := filepath.Dir(path)
	if err := os.MkdirAll(dir, 0700); err != nil {
		return err
	}
	file, err := os.CreateTemp(dir, ".api-*.tmp")
	if err != nil {
		return err
	}
	temp := file.Name()
	defer os.Remove(temp)
	if _, err := io.Copy(file, bytes.NewReader(raw)); err != nil {
		file.Close()
		return err
	}
	if err := file.Close(); err != nil {
		return err
	}
	return os.Rename(temp, path)
}

func writeJSONAtomic(path string, value any) error {
	raw, err := json.Marshal(value)
	if err != nil {
		return err
	}
	return writeBytesAtomic(path, raw)
}

func validID(id string) bool {
	if id == "" || utf8.RuneCountInString(id) > maxIDRunes || id == "." || id == ".." {
		return false
	}
	for _, r := range id {
		if !(r >= 'a' && r <= 'z' || r >= 'A' && r <= 'Z' || r >= '0' && r <= '9' || r == '.' || r == '_' || r == '-') {
			return false
		}
	}
	return true
}

func cleanText(value string) string {
	var out strings.Builder
	for _, r := range value {
		if !unicode.IsControl(r) {
			out.WriteRune(r)
		}
	}
	return strings.TrimSpace(out.String())
}

func loopbackHost(hostport string) bool {
	host, _, err := net.SplitHostPort(hostport)
	if err != nil {
		host = strings.Trim(hostport, "[]")
	}
	if strings.EqualFold(host, "localhost") {
		return true
	}
	ip := net.ParseIP(host)
	return ip != nil && ip.IsLoopback()
}

func methodNotAllowed(w http.ResponseWriter, method string) {
	w.Header().Set("Allow", method)
	writeError(w, http.StatusMethodNotAllowed, "method not allowed")
}

func writeError(w http.ResponseWriter, status int, message string) {
	writeJSON(w, status, map[string]string{"error": message})
}

func writeJSON(w http.ResponseWriter, status int, value any) {
	w.WriteHeader(status)
	_ = json.NewEncoder(w).Encode(value)
}
