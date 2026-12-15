package api

import (
	"bytes"
	"crypto/rand"
	"crypto/subtle"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"io"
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
)

var publicCommands = []string{
	"aiQuotaConfigure", "aiQuotaRefresh", "aiQuotaSourceAdd", "aiQuotaSourceRemove", "aiQuotaSourceTrigger",
	"appRuleAction", "appRuleClearUsage", "appRuleSave", "clearError", "collectLogs", "devicePreview",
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

type DisplayItem struct {
	ID        string    `json:"id"`
	Title     string    `json:"title"`
	Detail    string    `json:"detail,omitempty"`
	UpdatedAt time.Time `json:"updatedAt"`
}

type Service struct {
	mu      sync.Mutex
	items   []DisplayItem
	dataDir string
	plugin  string
	bridge  RequestFunc
	token   string
}

type endpointInfo struct {
	APIVersion int    `json:"apiVersion"`
	Address    string `json:"address"`
	BaseURL    string `json:"baseUrl"`
	Token      string `json:"token"`
}

func New(dataDir string, bridge RequestFunc) (*Service, error) {
	absolute, err := filepath.Abs(dataDir)
	if err != nil {
		return nil, err
	}
	s := &Service{
		dataDir: absolute,
		plugin:  filepath.Join(absolute, "api-display-plugin"),
		bridge:  bridge,
		items:   []DisplayItem{},
	}
	raw, err := os.ReadFile(filepath.Join(s.dataDir, "api-display.json"))
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return nil, err
	}
	if err == nil {
		if err := json.Unmarshal(raw, &s.items); err != nil {
			return nil, fmt.Errorf("read API display data: %w", err)
		}
		if len(raw) > maxBodyBytes {
			return nil, errors.New("API display data exceeds the storage limit")
		}
		if len(s.items) > maxItems {
			return nil, fmt.Errorf("API display data exceeds %d items", maxItems)
		}
		for i := range s.items {
			item := &s.items[i]
			item.ID = strings.TrimSpace(item.ID)
			item.Title = cleanText(item.Title)
			item.Detail = cleanText(item.Detail)
			if !validID(item.ID) || item.Title == "" ||
				utf8.RuneCountInString(item.Title) > maxTitleRunes ||
				utf8.RuneCountInString(item.Detail) > maxDetailRunes {
				return nil, errors.New("API display data contains an invalid item")
			}
		}
	}
	return s, nil
}

func Start(dataDir string, bridge RequestFunc) (*http.Server, error) {
	service, err := New(dataDir, bridge)
	if err != nil {
		return nil, err
	}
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
	go func() { _ = server.Serve(listener) }()
	return server, nil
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
		s.getNativeState(w)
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
		writeJSON(w, http.StatusOK, map[string]any{
			"apiVersion": 1,
			"endpoints": []string{
				"GET /api/v1/state", "POST /api/v1/commands/{command}",
				"POST /api/v1/display", "DELETE /api/v1/display/{id}",
				"GET /api/v1/status", "GET /api/v1/capabilities",
			},
			"commands": publicCommands,
			"reservedCommands": []string{
				"exit", "prepareUpdateExit", "restart", "ping", "heartbeat",
			},
			"display": map[string]any{
				"fields":   []string{"id", "title", "detail"},
				"maxItems": maxItems,
				"limits": map[string]int{
					"idCharacters":     maxIDRunes,
					"titleCharacters":  maxTitleRunes,
					"detailCharacters": maxDetailRunes,
					"requestBytes":     maxBodyBytes,
				},
			},
		})
	default:
		writeError(w, http.StatusNotFound, "endpoint not found")
	}
}

func (s *Service) authorized(r *http.Request) bool {
	if s.token == "" || len(r.Header.Values("Authorization")) != 1 {
		return false
	}
	scheme, token, ok := strings.Cut(r.Header.Get("Authorization"), " ")
	return ok && scheme == "Bearer" && subtle.ConstantTimeCompare([]byte(token), []byte(s.token)) == 1
}

func (s *Service) getNativeState(w http.ResponseWriter) {
	if s.bridge == nil {
		writeError(w, http.StatusServiceUnavailable, "native island is unavailable")
		return
	}
	state, err := s.bridge("state", nil)
	if err != nil {
		writeError(w, http.StatusServiceUnavailable, "native island is unavailable")
		return
	}
	writeJSON(w, http.StatusOK, state)
}

func (s *Service) postCommand(w http.ResponseWriter, r *http.Request) {
	command := strings.TrimPrefix(r.URL.Path, "/api/v1/commands/")
	if strings.Contains(command, "/") || !slices.Contains(publicCommands, command) {
		writeError(w, http.StatusNotFound, "command is not exposed")
		return
	}
	if s.bridge == nil {
		writeError(w, http.StatusServiceUnavailable, "native island is unavailable")
		return
	}
	mediaType, _, err := mime.ParseMediaType(r.Header.Get("Content-Type"))
	if err != nil || mediaType != "application/json" {
		writeError(w, http.StatusUnsupportedMediaType, "Content-Type must be application/json")
		return
	}
	r.Body = http.MaxBytesReader(w, r.Body, maxCommandBody)
	decoder := json.NewDecoder(r.Body)
	var value any
	if err := decoder.Decode(&value); err != nil {
		var maxBytesError *http.MaxBytesError
		if errors.As(err, &maxBytesError) {
			writeError(w, http.StatusRequestEntityTooLarge, "command value exceeds the request limit")
		} else {
			writeError(w, http.StatusBadRequest, "invalid JSON command value")
		}
		return
	}
	if err := decoder.Decode(new(any)); !errors.Is(err, io.EOF) {
		writeError(w, http.StatusBadRequest, "request must contain one JSON value")
		return
	}
	reply, err := s.bridge(command, value)
	if err != nil {
		writeError(w, http.StatusServiceUnavailable, "native command failed")
		return
	}
	status := http.StatusOK
	if reply["success"] == false {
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
	r.Body = http.MaxBytesReader(w, r.Body, maxBodyBytes)
	decoder := json.NewDecoder(r.Body)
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

	s.mu.Lock()
	defer s.mu.Unlock()
	index := -1
	for i := range s.items {
		if s.items[i].ID == display.ID {
			index = i
			break
		}
	}
	if index < 0 && len(s.items) >= maxItems {
		writeError(w, http.StatusConflict, "the display item limit has been reached")
		return
	}
	if index < 0 {
		s.items = append(s.items, display)
	} else {
		s.items[index] = display
	}
	if err := s.saveItemsAndPlugin(); err != nil {
		writeError(w, http.StatusInternalServerError, "could not save display item")
		return
	}
	if err := s.ensurePlugin(); err != nil {
		writeError(w, http.StatusServiceUnavailable, "could not connect the display plugin to DotIsle")
		return
	}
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
	s.mu.Lock()
	defer s.mu.Unlock()
	index := -1
	for i := range s.items {
		if s.items[i].ID == id {
			index = i
			break
		}
	}
	if index < 0 {
		writeError(w, http.StatusNotFound, "display item not found")
		return
	}
	s.items = append(s.items[:index], s.items[index+1:]...)
	if err := s.saveItemsAndPlugin(); err != nil {
		writeError(w, http.StatusInternalServerError, "could not remove display item")
		return
	}
	if len(s.items) == 0 {
		if err := s.removePlugin(); err != nil {
			writeError(w, http.StatusServiceUnavailable, "could not remove the display plugin from DotIsle")
			return
		}
	}
	writeJSON(w, http.StatusOK, map[string]any{"success": true, "id": id})
}

func (s *Service) getStatus(w http.ResponseWriter) {
	s.mu.Lock()
	defer s.mu.Unlock()
	items := append([]DisplayItem{}, s.items...)
	writeJSON(w, http.StatusOK, map[string]any{"items": items, "count": len(items), "maxItems": maxItems})
}

func (s *Service) saveItemsAndPlugin() error {
	if err := os.MkdirAll(s.dataDir, 0700); err != nil {
		return err
	}
	if err := writeJSONAtomic(filepath.Join(s.dataDir, "api-display.json"), s.items); err != nil {
		return err
	}
	if err := os.MkdirAll(s.plugin, 0700); err != nil {
		return err
	}
	blocks := make([]map[string]string, 0, len(s.items)*2)
	state := make(map[string]string, len(s.items)*2)
	for i, item := range s.items {
		titleKey := "item" + strconv.Itoa(i) + "Title"
		detailKey := "item" + strconv.Itoa(i) + "Detail"
		blocks = append(blocks, map[string]string{"kind": "text", "bind": titleKey})
		state[titleKey] = item.Title
		if item.Detail != "" {
			blocks = append(blocks, map[string]string{"kind": "text", "bind": detailKey})
			state[detailKey] = item.Detail
		}
	}
	if len(blocks) == 0 {
		blocks = append(blocks, map[string]string{"kind": "text", "text": "No API display items"})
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

func (s *Service) ensurePlugin() error {
	if s.bridge == nil {
		return errors.New("native bridge is unavailable")
	}
	state, err := s.bridge("state", nil)
	if err != nil {
		return err
	}
	if plugin := findPlugin(state, pluginID); plugin != nil {
		if plugin["enabled"] != true {
			reply, err := s.bridge("pluginEnable", map[string]any{"id": pluginID, "enabled": true})
			if err != nil {
				return err
			}
			if reply["success"] != true {
				return errors.New("plugin could not be enabled")
			}
		}
		return nil
	}
	reply, err := s.bridge("pluginInstall", map[string]any{"path": s.plugin})
	if err != nil {
		return err
	}
	if reply["success"] != true {
		return errors.New("plugin installation was rejected")
	}
	return nil
}

func (s *Service) removePlugin() error {
	if s.bridge == nil {
		return errors.New("native bridge is unavailable")
	}
	state, err := s.bridge("state", nil)
	if err != nil {
		return err
	}
	if findPlugin(state, pluginID) == nil {
		return nil
	}
	reply, err := s.bridge("pluginRemove", map[string]any{"id": pluginID})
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

func writeJSONAtomic(path string, value any) error {
	raw, err := json.Marshal(value)
	if err != nil {
		return err
	}
	dir := filepath.Dir(path)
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
