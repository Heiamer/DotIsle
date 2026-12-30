package widgetdeck

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"regexp"
	"slices"
	"strings"
	"time"

	"dotisle/settings/prefs"
)

const (
	DeckFormat             = "dotisle-deck"
	WidgetPackageFormat    = "dotisle-widget"
	CurrentSchemaVer       = 1
	MaxDeckWidgets         = 48
	MaxNumericExprLength   = 256
	MaxNumericExprDepth    = 16
	maxAuditNodeDepth      = 12
	maxAuditNodeCount      = 128
	maxConfigSanitizeDepth = 16
)

var validIDRe = regexp.MustCompile(`^[a-zA-Z0-9][a-zA-Z0-9._-]{1,63}$`)

// DeckWidgetEntry describes a single desktop widget slot inside a shareable .dotisle-deck layout.
type DeckWidgetEntry struct {
	ID         string         `json:"id"`
	Kind       string         `json:"kind"`
	Size       string         `json:"size"`
	Material   string         `json:"material,omitempty"`
	Opacity    float64        `json:"opacity,omitempty"`
	Scale      float64        `json:"scale,omitempty"`
	X          int            `json:"x,omitempty"`
	Y          int            `json:"y,omitempty"`
	HasCoords  bool           `json:"hasCoords,omitempty"`
	StackID    string         `json:"stackId,omitempty"`
	StackOrder int            `json:"stackOrder,omitempty"`
	Locked     bool           `json:"locked,omitempty"`
	Config     map[string]any `json:"config,omitempty"`
}

// DeckFile is a portable, integrity-checked desktop layout preset (.dotisle-deck).
type DeckFile struct {
	Format         string            `json:"format"`
	SchemaVersion  int               `json:"schemaVersion"`
	ID             string            `json:"id"`
	Name           string            `json:"name"`
	Description    string            `json:"description,omitempty"`
	Author         string            `json:"author,omitempty"`
	CreatedAt      string            `json:"createdAt,omitempty"`
	Glass          map[string]any    `json:"glass,omitempty"`
	Widgets        []DeckWidgetEntry `json:"widgets"`
	ChecksumSHA256 string            `json:"checksumSha256,omitempty"`
}

// WidgetPackage is a single-file shareable declarative widget archive (.dotisle-widget).
type WidgetPackage struct {
	Format         string         `json:"format"`
	SchemaVersion  int            `json:"schemaVersion"`
	ExportedAt     string         `json:"exportedAt,omitempty"`
	Spec           map[string]any `json:"spec"`
	ChecksumSHA256 string         `json:"checksumSha256,omitempty"`
}

// SandboxAudit summarizes the capability permissions requested by a declarative widget package.
type SandboxAudit struct {
	WidgetID           string   `json:"widgetId"`
	WidgetName         string   `json:"widgetName"`
	AllowedHosts       []string `json:"allowedHosts"`
	AllowSystemMetrics bool     `json:"allowSystemMetrics"`
	AllowOpenURL       bool     `json:"allowOpenUrl"`
	RiskLevel          string   `json:"riskLevel"` // "low" | "medium"
	SummaryZh          string   `json:"summaryZh"`
}

func computeDeckDigest(d DeckFile) (string, error) {
	copyDeck := d
	copyDeck.ChecksumSHA256 = ""
	raw, err := json.Marshal(copyDeck)
	if err != nil {
		return "", err
	}
	sum := sha256.Sum256(raw)
	return hex.EncodeToString(sum[:]), nil
}

func computeWidgetPackageDigest(p WidgetPackage) (string, error) {
	copyPkg := p
	copyPkg.ChecksumSHA256 = ""
	raw, err := json.Marshal(copyPkg)
	if err != nil {
		return "", err
	}
	sum := sha256.Sum256(raw)
	return hex.EncodeToString(sum[:]), nil
}

func sanitizeSize(size string) string {
	switch strings.ToLower(strings.TrimSpace(size)) {
	case "small", "2x2":
		return "small"
	case "large", "4x4":
		return "large"
	default:
		return "medium"
	}
}

func sanitizeMaterial(mat string) string {
	switch strings.TrimSpace(mat) {
	case "liquidGlass", "monetFrost", "colorCard", "solidDark", "solidLight":
		return strings.TrimSpace(mat)
	default:
		return "liquidGlass"
	}
}

// IsSafeNumericExpr 校验声明式小组件数值表达式（value / max）长度与括号嵌套深度，
// 与 C++ 内核 declarative_widget_core.h 的 kMaxExprLength (256) / kMaxExprDepth (16) 保持一致。
func IsSafeNumericExpr(expr string) bool {
	if len(expr) > MaxNumericExprLength {
		return false
	}
	trimmed := strings.Trim(expr, " \t\r\n")
	if trimmed == "" {
		return true
	}
	if len(trimmed) >= 4 && strings.HasPrefix(trimmed, "{{") && strings.HasSuffix(trimmed, "}}") {
		trimmed = strings.Trim(trimmed[2:len(trimmed)-2], " \t\r\n")
	}
	depth := 0
	maxDepth := 0
	for i := 0; i < len(trimmed); i++ {
		switch trimmed[i] {
		case '(':
			depth++
			if depth > maxDepth {
				maxDepth = depth
			}
			if maxDepth > MaxNumericExprDepth {
				return false
			}
		case ')':
			if depth > 0 {
				depth--
			}
		}
	}
	return true
}

// 与 Cpp/island-core/src/launch_target_security.h 保持 1:1 对齐的 48 个危险可执行/脚本/快捷方式扩展名集合。
var dangerousDeckExtensions = map[string]struct{}{
	".exe": {}, ".com": {}, ".bat": {}, ".cmd": {},
	".ps1": {}, ".ps2": {}, ".psc1": {}, ".ps1xml": {}, ".psm1": {}, ".psd1": {},
	".vbs": {}, ".vbe": {}, ".js": {}, ".jse": {}, ".wsf": {}, ".wsh": {}, ".hta": {}, ".scr": {},
	".msi": {}, ".msp": {}, ".msix": {}, ".appx": {}, ".pif": {},
	".lnk": {}, ".url": {}, ".website": {}, ".scf": {},
	".reg": {}, ".inf": {}, ".cpl": {}, ".chm": {}, ".msc": {},
	".jar": {}, ".dll": {}, ".sys": {}, ".ocx": {},
	".application": {}, ".appref-ms": {}, ".diagcab": {}, ".settingcontent-ms": {}, ".gadget": {},
	".iso": {}, ".img": {}, ".vhd": {}, ".vhdx": {},
	".py": {}, ".pyw": {}, ".sh": {},
}

func isDeckASCIIAlpha(ch byte) bool {
	return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')
}

func isDeckASCIIDigit(ch byte) bool {
	return ch >= '0' && ch <= '9'
}

func isDeckPathSep(ch byte) bool {
	return ch == '\\' || ch == '/'
}

func isValidDeckHTTPSURL(raw string) bool {
	for i := 0; i < len(raw); i++ {
		ch := raw[i]
		if ch <= 0x20 || ch == 0x7f || ch == '\\' {
			return false
		}
	}
	rest := raw[8:]
	if rest == "" {
		return false
	}
	pathSep := strings.IndexAny(rest, "/?#")
	authority := rest
	if pathSep >= 0 {
		authority = rest[:pathSep]
	}
	if authority == "" || strings.ContainsRune(authority, '@') {
		return false
	}

	host := authority
	port := ""
	if authority[0] == '[' {
		closeIdx := strings.IndexByte(authority, ']')
		if closeIdx <= 1 {
			return false
		}
		host = authority[1:closeIdx]
		for i := 0; i < len(host); i++ {
			c := host[i]
			hex := (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')
			if !hex && c != ':' && c != '.' {
				return false
			}
		}
		if closeIdx+1 < len(authority) {
			if authority[closeIdx+1] != ':' {
				return false
			}
			port = authority[closeIdx+2:]
			if port == "" {
				return false
			}
		}
	} else {
		if colon := strings.LastIndexByte(authority, ':'); colon >= 0 {
			host = authority[:colon]
			port = authority[colon+1:]
			if port == "" {
				return false
			}
		}
		if host == "" || host[0] == '.' || host[len(host)-1] == '.' || strings.Contains(host, "..") {
			return false
		}
		for i := 0; i < len(host); i++ {
			c := host[i]
			if !isDeckASCIIAlpha(c) && !isDeckASCIIDigit(c) && c != '.' && c != '-' {
				return false
			}
		}
	}

	if port != "" {
		if len(port) > 5 {
			return false
		}
		portNum := 0
		for i := 0; i < len(port); i++ {
			if !isDeckASCIIDigit(port[i]) {
				return false
			}
			portNum = portNum*10 + int(port[i]-'0')
		}
		if portNum <= 0 || portNum > 65535 {
			return false
		}
	}
	return true
}

func hasDeckURISchemePrefix(target string) bool {
	colon := strings.IndexByte(target, ':')
	if colon <= 0 {
		return false
	}
	if colon == 1 && isDeckASCIIAlpha(target[0]) {
		// Windows 盘符路径（例如 C:\... 或 C:foo.txt）交给本地路径分支处理
		return false
	}
	if !isDeckASCIIAlpha(target[0]) {
		return false
	}
	for i := 1; i < colon; i++ {
		c := target[i]
		if !isDeckASCIIAlpha(c) && !isDeckASCIIDigit(c) && c != '+' && c != '-' && c != '.' {
			return false
		}
	}
	return true
}

// IsSafeDeckLaunchTarget 严格校验桌搭配置中的启动目标、目录与快捷项路径，
// 与 Cpp/island-core/src/launch_target_security.h 的路径/协议/扩展名策略保持一致。
func IsSafeDeckLaunchTarget(target string) bool {
	if len(target) == 0 || len(target) > 2048 {
		return false
	}
	for i := 0; i < len(target); i++ {
		if target[i] < 0x20 || target[i] == 0x7f {
			return false
		}
	}
	if target[0] == ' ' || target[len(target)-1] == ' ' {
		return false
	}

	lowerPrefix := strings.ToLower(target)
	if strings.HasPrefix(lowerPrefix, "https://") {
		return isValidDeckHTTPSURL(target)
	}
	if hasDeckURISchemePrefix(target) {
		return false
	}

	// 阻断 UNC（\\、//、\/、/\）、设备路径（\\.\、\\?\）与 NT 对象命名空间（\??\）
	if len(target) >= 2 && isDeckPathSep(target[0]) && isDeckPathSep(target[1]) {
		return false
	}
	if len(target) >= 4 && isDeckPathSep(target[0]) && target[1] == '?' && target[2] == '?' && isDeckPathSep(target[3]) {
		return false
	}

	scanStart := 0
	if len(target) >= 3 && isDeckASCIIAlpha(target[0]) && target[1] == ':' && isDeckPathSep(target[2]) {
		scanStart = 3
		for i := scanStart; i < len(target); i++ {
			ch := target[i]
			if ch == ':' || ch == '<' || ch == '>' || ch == '"' || ch == '|' || ch == '?' || ch == '*' {
				return false
			}
		}
	} else if target[0] == '/' {
		if strings.ContainsAny(target, `\:`) {
			return false
		}
		scanStart = 1
	} else {
		if strings.ContainsAny(target, `:<>|?*`) || strings.ContainsRune(target, '"') {
			return false
		}
		scanStart = 0
	}

	// 逐段检查：禁止 `.` / `..` 目录穿越段，禁止段尾点号或空格
	lastSegment := ""
	for pos := scanStart; pos < len(target); {
		for pos < len(target) && isDeckPathSep(target[pos]) {
			pos++
		}
		if pos >= len(target) {
			break
		}
		next := pos
		for next < len(target) && !isDeckPathSep(target[next]) {
			next++
		}
		seg := target[pos:next]
		if seg == "." || seg == ".." {
			return false
		}
		if last := seg[len(seg)-1]; last == '.' || last == ' ' {
			return false
		}
		lastSegment = seg
		pos = next
	}

	if lastSegment != "" {
		if dot := strings.LastIndexByte(lastSegment, '.'); dot >= 0 {
			ext := strings.ToLower(lastSegment[dot:])
			if _, blocked := dangerousDeckExtensions[ext]; blocked {
				return false
			}
		}
	}
	return true
}

func isDangerousLocalPath(v string) bool {
	return !IsSafeDeckLaunchTarget(v)
}

func isBlockedConfigKey(k string) bool {
	if prefs.IsSensitiveKeyName(k) {
		return true
	}
	norm := strings.ToLower(strings.TrimSpace(k))
	norm = strings.ReplaceAll(norm, "-", "_")
	norm = strings.ReplaceAll(norm, ".", "_")
	switch norm {
	case "command", "shell", "exec", "powershell", "scriptpath", "script_path", "dllpath", "dll_path":
		return true
	default:
		return false
	}
}

func sanitizeWidgetConfig(cfg map[string]any) map[string]any {
	return sanitizeConfigMap(cfg, 0)
}

func sanitizeConfigMap(cfg map[string]any, depth int) map[string]any {
	if len(cfg) == 0 || depth > maxConfigSanitizeDepth {
		return nil
	}
	out := make(map[string]any, len(cfg))
	for k, v := range cfg {
		if strings.EqualFold(k, "declarativeSpec") {
			// declarativeSpec 保留供 AuditWidgetSpec 严格沙箱审计，避免剥离其内部 schema 的 "key" 字段
			out[k] = v
			continue
		}
		if isBlockedConfigKey(k) {
			// 导出的桌搭包严禁携带任意层级/大小写变体的敏感凭据或命令字段
			continue
		}
		lk := strings.ToLower(strings.TrimSpace(k))
		switch lk {
		case "target", "folder", "path":
			if s, ok := v.(string); ok {
				if isDangerousLocalPath(s) {
					continue
				}
				out[k] = s
				continue
			}
		case "items":
			if arr, ok := v.([]any); ok {
				cleanedItems := sanitizeLaunchItems(arr, depth+1)
				if len(cleanedItems) > 0 {
					out[k] = cleanedItems
				}
				continue
			}
		}
		if cleaned, keep := sanitizeConfigValue(v, depth+1); keep {
			out[k] = cleaned
		}
	}
	if len(out) == 0 {
		return nil
	}
	return out
}

func sanitizeLaunchItems(items []any, depth int) []any {
	if len(items) == 0 || depth > maxConfigSanitizeDepth {
		return nil
	}
	out := make([]any, 0, len(items))
	for _, elem := range items {
		switch item := elem.(type) {
		case string:
			if !isDangerousLocalPath(item) {
				out = append(out, item)
			}
		case map[string]any:
			if hasUnsafeItemPathField(item) {
				continue
			}
			if cleaned := sanitizeConfigMap(item, depth+1); len(cleaned) > 0 {
				out = append(out, cleaned)
			}
		default:
			if cleaned, keep := sanitizeConfigValue(elem, depth+1); keep {
				out = append(out, cleaned)
			}
		}
	}
	return out
}

func hasUnsafeItemPathField(item map[string]any) bool {
	for k, v := range item {
		lk := strings.ToLower(strings.TrimSpace(k))
		if lk == "target" || lk == "path" || lk == "folder" {
			if s, ok := v.(string); ok && isDangerousLocalPath(s) {
				return true
			}
		}
	}
	return false
}

func sanitizeConfigValue(v any, depth int) (any, bool) {
	if depth > maxConfigSanitizeDepth {
		return nil, false
	}
	switch val := v.(type) {
	case map[string]any:
		cleaned := sanitizeConfigMap(val, depth)
		if len(cleaned) == 0 {
			return nil, false
		}
		return cleaned, true
	case []any:
		out := make([]any, 0, len(val))
		for _, elem := range val {
			if cleaned, keep := sanitizeConfigValue(elem, depth+1); keep {
				out = append(out, cleaned)
			}
		}
		return out, true
	default:
		return v, true
	}
}

func auditDeckWidgetDeclarativeSpec(kind string, cfg map[string]any) error {
	isDeclKind := strings.EqualFold(kind, "declarative") || strings.EqualFold(kind, "plugin")
	var rawSpec any
	foundSpec := false
	for k, v := range cfg {
		if strings.EqualFold(k, "declarativeSpec") {
			rawSpec = v
			foundSpec = true
			break
		}
	}
	if !foundSpec {
		if isDeclKind {
			return fmt.Errorf("安全沙箱拦截：%s 类型组件缺少 declarativeSpec 声明式规范", kind)
		}
		return nil
	}

	var specMap map[string]any
	switch sp := rawSpec.(type) {
	case map[string]any:
		specMap = sp
	case string:
		trimmed := strings.TrimSpace(sp)
		if trimmed == "" || len(trimmed) > 64*1024 {
			return errors.New("安全沙箱拦截：declarativeSpec 声明式规范为空或超过 64 KiB 上限")
		}
		if err := json.Unmarshal([]byte(trimmed), &specMap); err != nil {
			return fmt.Errorf("安全沙箱拦截：declarativeSpec JSON 解析失败：%w", err)
		}
	default:
		return errors.New("安全沙箱拦截：declarativeSpec 必须是 JSON 对象或 JSON 字符串")
	}
	if _, err := AuditWidgetSpec(specMap); err != nil {
		return fmt.Errorf("声明式组件沙箱审计失败：%w", err)
	}
	return nil
}

// ExportDeck builds a canonical, integrity-signed .dotisle-deck JSON payload from live state widgets.
func ExportDeck(name, description, author string, liveWidgets []any, glass map[string]any) ([]byte, DeckFile, error) {
	if strings.TrimSpace(name) == "" {
		name = "我的点屿桌搭"
	}
	deck := DeckFile{
		Format:        DeckFormat,
		SchemaVersion: CurrentSchemaVer,
		ID:            fmt.Sprintf("deck-%d", time.Now().UTC().Unix()),
		Name:          strings.TrimSpace(name),
		Description:   strings.TrimSpace(description),
		Author:        strings.TrimSpace(author),
		CreatedAt:     time.Now().UTC().Format(time.RFC3339),
		Glass:         glass,
		Widgets:       make([]DeckWidgetEntry, 0, len(liveWidgets)),
	}
	for idx, raw := range liveWidgets {
		if len(deck.Widgets) >= MaxDeckWidgets {
			break
		}
		m, ok := raw.(map[string]any)
		if !ok {
			continue
		}
		kind, _ := m["kind"].(string)
		if strings.TrimSpace(kind) == "" {
			continue
		}
		id, _ := m["id"].(string)
		if !validIDRe.MatchString(id) {
			id = fmt.Sprintf("w-%d", idx+1)
		}
		size, _ := m["size"].(string)
		mat, _ := m["material"].(string)
		opacity := 1.0
		if v, ok := m["opacity"].(float64); ok && v >= 0.05 && v <= 1.0 {
			opacity = v
		}
		scale := 1.0
		if v, ok := m["scale"].(float64); ok && v >= 0.75 && v <= 2.0 {
			scale = v
		}
		entry := DeckWidgetEntry{
			ID:       id,
			Kind:     strings.TrimSpace(kind),
			Size:     sanitizeSize(size),
			Material: sanitizeMaterial(mat),
			Opacity:  opacity,
			Scale:    scale,
		}
		if xv, okX := m["x"].(float64); okX {
			if yv, okY := m["y"].(float64); okY {
				entry.X = int(xv)
				entry.Y = int(yv)
				entry.HasCoords = true
			}
		}
		if sid, ok := m["stackId"].(string); ok && strings.TrimSpace(sid) != "" {
			entry.StackID = strings.TrimSpace(sid)
		}
		if so, ok := m["stackOrder"].(float64); ok {
			entry.StackOrder = int(so)
		}
		if lk, ok := m["locked"].(bool); ok {
			entry.Locked = lk
		}
		if cfg, ok := m["config"].(map[string]any); ok {
			entry.Config = sanitizeWidgetConfig(cfg)
		}
		if err := auditDeckWidgetDeclarativeSpec(entry.Kind, entry.Config); err != nil {
			return nil, DeckFile{}, fmt.Errorf("第 %d 个小组件（%s）未通过安全审计：%w", len(deck.Widgets)+1, entry.ID, err)
		}
		deck.Widgets = append(deck.Widgets, entry)
	}
	digest, err := computeDeckDigest(deck)
	if err != nil {
		return nil, DeckFile{}, err
	}
	deck.ChecksumSHA256 = digest
	encoded, err := json.MarshalIndent(deck, "", "  ")
	if err != nil {
		return nil, DeckFile{}, err
	}
	return encoded, deck, nil
}

// ParseAndValidateDeck parses, verifies integrity, and sanitizes an imported .dotisle-deck file.
func ParseAndValidateDeck(raw []byte) (DeckFile, error) {
	if len(raw) == 0 || len(raw) > 2*1024*1024 {
		return DeckFile{}, errors.New("桌搭方案文件为空或超过 2 MiB 上限")
	}
	var deck DeckFile
	if err := json.Unmarshal(raw, &deck); err != nil {
		return DeckFile{}, fmt.Errorf("桌搭方案 JSON 格式无效：%w", err)
	}
	if deck.Format != DeckFormat {
		return DeckFile{}, fmt.Errorf("不支持的桌搭文件格式：%q（期望 %q）", deck.Format, DeckFormat)
	}
	if deck.SchemaVersion != CurrentSchemaVer {
		return DeckFile{}, fmt.Errorf("不支持的桌搭协议版本：%d", deck.SchemaVersion)
	}
	if strings.TrimSpace(deck.Name) == "" {
		return DeckFile{}, errors.New("桌搭方案缺少名称")
	}
	if len(deck.Widgets) == 0 {
		return DeckFile{}, errors.New("桌搭方案不包含任何小组件")
	}
	if len(deck.Widgets) > MaxDeckWidgets {
		return DeckFile{}, fmt.Errorf("桌搭方案小组件数量超过上限（最多 %d 个）", MaxDeckWidgets)
	}
	if deck.ChecksumSHA256 != "" {
		expected, err := computeDeckDigest(deck)
		if err != nil {
			return DeckFile{}, err
		}
		if !strings.EqualFold(deck.ChecksumSHA256, expected) {
			return DeckFile{}, errors.New("桌搭方案 SHA-256 完整性校验失败，文件可能已被篡改或损坏")
		}
	}
	for i := range deck.Widgets {
		w := &deck.Widgets[i]
		w.Kind = strings.TrimSpace(w.Kind)
		if w.Kind == "" {
			return DeckFile{}, fmt.Errorf("第 %d 个小组件缺少类型 kind", i+1)
		}
		if !validIDRe.MatchString(w.ID) {
			w.ID = fmt.Sprintf("deck-w-%d", i+1)
		}
		w.Size = sanitizeSize(w.Size)
		w.Material = sanitizeMaterial(w.Material)
		if w.Opacity < 0.05 || w.Opacity > 1.0 {
			w.Opacity = 1.0
		}
		if w.Scale < 0.75 || w.Scale > 2.0 {
			w.Scale = 1.0
		}
		w.Config = sanitizeWidgetConfig(w.Config)
		if err := auditDeckWidgetDeclarativeSpec(w.Kind, w.Config); err != nil {
			return DeckFile{}, fmt.Errorf("第 %d 个小组件（%s）未通过安全审计：%w", i+1, w.ID, err)
		}
	}
	return deck, nil
}

// ToWidgetAddPayloads converts a validated DeckFile into normalized widgetAdd IPC payloads.
func (d DeckFile) ToWidgetAddPayloads(existingIDs map[string]bool) []map[string]any {
	used := make(map[string]bool, len(existingIDs)+len(d.Widgets))
	for k, v := range existingIDs {
		if v {
			used[k] = true
		}
	}
	stackRemap := map[string]string{}
	out := make([]map[string]any, 0, len(d.Widgets))
	for i, w := range d.Widgets {
		id := w.ID
		if used[id] || id == "" {
			id = fmt.Sprintf("%s-%d", w.Kind, i+1)
			for suffix := 2; used[id]; suffix++ {
				id = fmt.Sprintf("%s-%d-%d", w.Kind, i+1, suffix)
			}
		}
		used[id] = true
		item := map[string]any{
			"id":       id,
			"kind":     w.Kind,
			"size":     w.Size,
			"material": w.Material,
			"opacity":  w.Opacity,
			"scale":    w.Scale,
			"hidden":   false,
			"locked":   w.Locked,
		}
		if w.HasCoords {
			item["x"] = w.X
			item["y"] = w.Y
		}
		if w.StackID != "" {
			mapped, ok := stackRemap[w.StackID]
			if !ok {
				mapped = fmt.Sprintf("stack-%s-%d", d.ID, len(stackRemap)+1)
				stackRemap[w.StackID] = mapped
			}
			item["stackId"] = mapped
			item["stackOrder"] = w.StackOrder
		}
		if len(w.Config) > 0 {
			item["config"] = w.Config
		}
		out = append(out, item)
	}
	return out
}

// ExportWidgetPackage wraps a declarative widget spec into an integrity-checked .dotisle-widget package.
func ExportWidgetPackage(spec map[string]any) ([]byte, WidgetPackage, error) {
	if _, err := AuditWidgetSpec(spec); err != nil {
		return nil, WidgetPackage{}, err
	}
	pkg := WidgetPackage{
		Format:        WidgetPackageFormat,
		SchemaVersion: CurrentSchemaVer,
		ExportedAt:    time.Now().UTC().Format(time.RFC3339),
		Spec:          spec,
	}
	digest, err := computeWidgetPackageDigest(pkg)
	if err != nil {
		return nil, WidgetPackage{}, err
	}
	pkg.ChecksumSHA256 = digest
	encoded, err := json.MarshalIndent(pkg, "", "  ")
	if err != nil {
		return nil, WidgetPackage{}, err
	}
	return encoded, pkg, nil
}

// ParseWidgetPackage parses and audits an imported .dotisle-widget file.
func ParseWidgetPackage(raw []byte) (WidgetPackage, SandboxAudit, error) {
	if len(raw) == 0 || len(raw) > 256*1024 {
		return WidgetPackage{}, SandboxAudit{}, errors.New("组件包为空或超过 256 KiB 安全上限")
	}
	var pkg WidgetPackage
	if err := json.Unmarshal(raw, &pkg); err != nil {
		return WidgetPackage{}, SandboxAudit{}, fmt.Errorf("组件包 JSON 解析失败：%w", err)
	}
	if pkg.Format != WidgetPackageFormat || pkg.SchemaVersion != CurrentSchemaVer {
		return WidgetPackage{}, SandboxAudit{}, errors.New("组件包格式或版本不受支持")
	}
	if pkg.ChecksumSHA256 != "" {
		expected, err := computeWidgetPackageDigest(pkg)
		if err != nil {
			return WidgetPackage{}, SandboxAudit{}, err
		}
		if !strings.EqualFold(pkg.ChecksumSHA256, expected) {
			return WidgetPackage{}, SandboxAudit{}, errors.New("组件包 SHA-256 完整性校验失败")
		}
	}
	audit, err := AuditWidgetSpec(pkg.Spec)
	if err != nil {
		return WidgetPackage{}, SandboxAudit{}, err
	}
	return pkg, audit, nil
}

// AuditWidgetSpec performs static capability-sandbox auditing on a declarative widget spec.
func AuditWidgetSpec(spec map[string]any) (SandboxAudit, error) {
	if len(spec) == 0 {
		return SandboxAudit{}, errors.New("声明式组件规范为空")
	}
	for _, forbidden := range []string{"command", "shell", "exec", "powershell", "scriptPath", "dllPath"} {
		if _, bad := spec[forbidden]; bad {
			return SandboxAudit{}, fmt.Errorf("安全沙箱拦截：禁止声明 %s 字段", forbidden)
		}
	}
	id, _ := spec["id"].(string)
	name, _ := spec["name"].(string)
	if !validIDRe.MatchString(id) || strings.TrimSpace(name) == "" {
		return SandboxAudit{}, errors.New("声明式组件缺少合法 id 或 name")
	}
	audit := SandboxAudit{
		WidgetID:   id,
		WidgetName: strings.TrimSpace(name),
		RiskLevel:  "low",
	}
	if perms, ok := spec["permissions"].(map[string]any); ok {
		audit.AllowSystemMetrics, _ = perms["allowSystemMetrics"].(bool)
		audit.AllowOpenURL, _ = perms["allowOpenUrl"].(bool)
		if hosts, ok := perms["allowedHosts"].([]any); ok {
			if len(hosts) > 8 {
				return SandboxAudit{}, errors.New("权限白名单域名数量不得超过 8 个")
			}
			for _, h := range hosts {
				hs, _ := h.(string)
				hs = strings.ToLower(strings.TrimSpace(hs))
				if !isSafePublicHost(hs) {
					return SandboxAudit{}, fmt.Errorf("权限白名单包含不安全主机：%q", hs)
				}
				audit.AllowedHosts = append(audit.AllowedHosts, hs)
			}
		}
	}
	if err := auditSpecLayoutExpressions(spec); err != nil {
		return SandboxAudit{}, err
	}
	if len(audit.AllowedHosts) > 0 || audit.AllowOpenURL {
		audit.RiskLevel = "medium"
		audit.SummaryZh = fmt.Sprintf("请求访问 %d 个公网白名单域名", len(audit.AllowedHosts))
	} else if audit.AllowSystemMetrics {
		audit.SummaryZh = "纯离线运行 · 仅只读系统性能指标"
	} else {
		audit.SummaryZh = "纯离线运行 · 零网络与零系统权限"
	}
	return audit, nil
}

func auditSpecLayoutExpressions(spec map[string]any) error {
	totalNodes := 0
	if layouts, ok := spec["layouts"].(map[string]any); ok {
		keys := make([]string, 0, len(layouts))
		for k := range layouts {
			keys = append(keys, k)
		}
		slices.Sort(keys)
		for _, k := range keys {
			if err := auditNodeExpressions(layouts[k], "$.layouts."+k, 1, &totalNodes); err != nil {
				return err
			}
		}
	}
	if single, ok := spec["layout"]; ok {
		if err := auditNodeExpressions(single, "$.layout", 1, &totalNodes); err != nil {
			return err
		}
	}
	return nil
}

func auditNodeExpressions(raw any, path string, depth int, totalNodes *int) error {
	if depth > maxAuditNodeDepth {
		return fmt.Errorf("安全沙箱拦截：节点 %s 嵌套深度超过 %d 层安全上限", path, maxAuditNodeDepth)
	}
	*totalNodes++
	if *totalNodes > maxAuditNodeCount {
		return fmt.Errorf("安全沙箱拦截：组件节点总数超过 %d 个安全上限", maxAuditNodeCount)
	}
	obj, ok := raw.(map[string]any)
	if !ok {
		return nil
	}
	for _, field := range []string{"value", "max"} {
		if s, ok := obj[field].(string); ok && s != "" {
			if !IsSafeNumericExpr(s) {
				return fmt.Errorf("安全沙箱拦截：节点 %s.%s 数值表达式长度超过 %d 字节或嵌套深度超过 %d 层安全上限",
					path, field, MaxNumericExprLength, MaxNumericExprDepth)
			}
		}
	}
	if rawChildren, exists := obj["children"]; exists {
		if arr, ok := rawChildren.([]any); ok {
			for i, ch := range arr {
				if err := auditNodeExpressions(ch, fmt.Sprintf("%s.children[%d]", path, i), depth+1, totalNodes); err != nil {
					return err
				}
			}
		}
	}
	return nil
}

func isSafePublicHost(hs string) bool {
	if len(hs) < 4 || len(hs) > 253 {
		return false
	}
	if hs == "localhost" || strings.HasPrefix(hs, ".") || strings.HasSuffix(hs, ".") || strings.Contains(hs, "..") {
		return false
	}
	if strings.ContainsAny(hs, "*:/@ \t\r\n") {
		return false
	}
	if !strings.Contains(hs, ".") {
		return false
	}
	if net.ParseIP(hs) != nil {
		return false
	}
	for _, suf := range []string{".local", ".localhost", ".internal", ".lan", ".home", ".arpa"} {
		if strings.HasSuffix(hs, suf) {
			return false
		}
	}
	for _, r := range hs {
		if (r >= 'a' && r <= 'z') || (r >= '0' && r <= '9') || r == '.' || r == '-' {
			continue
		}
		return false
	}
	return true
}

// BuiltinDeckPresets returns 4 curated, ready-to-apply desktop layouts.
func BuiltinDeckPresets() []DeckFile {
	return []DeckFile{
		{
			Format:        DeckFormat,
			SchemaVersion: CurrentSchemaVer,
			ID:            "preset-liquid-minimal",
			Name:          "流光玻璃极简桌搭",
			Description:   "透明翻页时钟 + 实时天气 + 音乐与时光拍立得，低打扰高通透桌面氛围。",
			Author:        "DotIsle 官方精选",
			Widgets: []DeckWidgetEntry{
				{ID: "lm-clock", Kind: "flipClock", Size: "medium", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0},
				{ID: "lm-weather", Kind: "weather", Size: "small", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0},
				{ID: "lm-music", Kind: "vinylRecord", Size: "small", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0},
				{ID: "lm-memories", Kind: "polaroidMemories", Size: "medium", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0},
			},
		},
		{
			Format:        DeckFormat,
			SchemaVersion: CurrentSchemaVer,
			ID:            "preset-dev-cockpit",
			Name:          "程序员 AI 驾驶舱",
			Description:   "AI Agent 实时看板 + AI 额度监控 + 性能探针与网络延迟波形 + 智能叠放日程/待办。",
			Author:        "DotIsle 官方精选",
			Widgets: []DeckWidgetEntry{
				{ID: "dev-ai", Kind: "aiAgentBoard", Size: "medium", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0},
				{ID: "dev-quota", Kind: "aiQuota", Size: "medium", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0},
				{ID: "dev-sys", Kind: "systemPro", Size: "medium", Material: "monetFrost", Opacity: 1.0, Scale: 1.0},
				{ID: "dev-net", Kind: "netQuality", Size: "small", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0},
				{ID: "dev-todo", Kind: "todos", Size: "small", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0, StackID: "stack-dev-work", StackOrder: 0},
				{ID: "dev-cal", Kind: "schedule", Size: "small", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0, StackID: "stack-dev-work", StackOrder: 1},
			},
		},
		{
			Format:        DeckFormat,
			SchemaVersion: CurrentSchemaVer,
			ID:            "preset-focus-study",
			Name:          "高效专注学习台",
			Description:   "番茄专注计时 + 效率三环 + 待办清单 + 饮水打卡与白噪音叠放，沉浸无干扰。",
			Author:        "DotIsle 官方精选",
			Widgets: []DeckWidgetEntry{
				{ID: "st-focus", Kind: "focus", Size: "medium", Material: "monetFrost", Opacity: 1.0, Scale: 1.0},
				{ID: "st-rings", Kind: "activityRings", Size: "small", Material: "monetFrost", Opacity: 1.0, Scale: 1.0},
				{ID: "st-water", Kind: "waterGoal", Size: "small", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0, StackID: "stack-study-care", StackOrder: 0},
				{ID: "st-noise", Kind: "whiteNoise", Size: "small", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0, StackID: "stack-study-care", StackOrder: 1},
				{ID: "st-todos", Kind: "todos", Size: "medium", Material: "monetFrost", Opacity: 1.0, Scale: 1.0},
			},
		},
		{
			Format:        DeckFormat,
			SchemaVersion: CurrentSchemaVer,
			ID:            "preset-music-gallery",
			Name:          "沉浸音乐与控制中心",
			Description:   "大号音乐黑胶 + 音量亮度双滑块 + 无线外设电量 + 快捷控制矩阵与拍立得相册。",
			Author:        "DotIsle 官方精选",
			Widgets: []DeckWidgetEntry{
				{ID: "mg-music", Kind: "music", Size: "medium", Material: "colorCard", Opacity: 1.0, Scale: 1.0},
				{ID: "mg-vol", Kind: "volumeSlider", Size: "small", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0},
				{ID: "mg-bt", Kind: "wireless", Size: "small", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0},
				{ID: "mg-photo", Kind: "polaroidMemories", Size: "medium", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0},
				{ID: "mg-dock", Kind: "quickToggle", Size: "medium", Material: "liquidGlass", Opacity: 1.0, Scale: 1.0},
			},
		},
	}
}
