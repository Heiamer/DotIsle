package widgetdeck

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"regexp"
	"strings"
	"time"
)

const (
	DeckFormat          = "dotisle-deck"
	WidgetPackageFormat = "dotisle-widget"
	CurrentSchemaVer    = 1
	MaxDeckWidgets      = 48
)

var validIDRe = regexp.MustCompile(`^[a-zA-Z0-9][a-zA-Z0-9._-]{1,63}$`)

// DeckWidgetEntry describes a single desktop widget slot inside a shareable .dotisle-deck layout.
type DeckWidgetEntry struct {
	ID              string         `json:"id"`
	Kind            string         `json:"kind"`
	Size            string         `json:"size"`
	Style           string         `json:"style,omitempty"`
	Material        string         `json:"material,omitempty"`
	DisplayPosition string         `json:"displayPosition,omitempty"`
	Opacity         float64        `json:"opacity,omitempty"`
	Scale           float64        `json:"scale,omitempty"`
	X               int            `json:"x,omitempty"`
	Y               int            `json:"y,omitempty"`
	HasCoords       bool           `json:"hasCoords,omitempty"`
	StackID         string         `json:"stackId,omitempty"`
	StackOrder      int            `json:"stackOrder,omitempty"`
	Locked          bool           `json:"locked,omitempty"`
	Hidden          bool           `json:"hidden,omitempty"`
	Config          map[string]any `json:"config,omitempty"`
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

func stripUTF8BOM(raw []byte) []byte {
	return bytes.TrimPrefix(raw, []byte{0xEF, 0xBB, 0xBF})
}

var allowedWidgetSizes = map[string]string{
	"small":  "small",
	"medium": "medium",
	"large":  "large",
	"1x1":    "1x1",
	"2x1":    "2x1",
	"2x2":    "2x2",
	"3x2":    "3x2",
	"4x1":    "4x1",
	"4x2":    "4x2",
	"4x4":    "4x4",
	"5x2":    "5x2",
	"6x2":    "6x2",
	"7x2":    "7x2",
}

func sanitizeSize(size string) (string, error) {
	norm := strings.ToLower(strings.TrimSpace(size))
	if canon, ok := allowedWidgetSizes[norm]; ok {
		return canon, nil
	}
	return "", fmt.Errorf("不支持的小组件尺寸规格：%q", size)
}

func isValidCoord(v int) bool {
	return v >= -32768 && v <= 32768
}

func sanitizeMaterial(mat string) string {
	switch strings.TrimSpace(mat) {
	case "liquidGlass", "monetFrost", "colorCard", "solidDark", "solidLight":
		return strings.TrimSpace(mat)
	default:
		return "liquidGlass"
	}
}

func isDangerousLocalPath(v string) bool {
	lower := strings.ToLower(strings.TrimSpace(v))
	if strings.HasPrefix(lower, `\\`) || strings.HasPrefix(lower, "//") {
		return true
	}
	for _, ext := range []string{".bat", ".cmd", ".ps1", ".vbs", ".vbe", ".js", ".jse", ".wsf", ".hta", ".scr", ".reg"} {
		if strings.HasSuffix(lower, ext) {
			return true
		}
	}
	return false
}

func sanitizeWidgetConfig(cfg map[string]any) map[string]any {
	if len(cfg) == 0 {
		return nil
	}
	out := make(map[string]any, len(cfg))
	for k, v := range cfg {
		switch k {
		case "command", "shell", "exec", "powershell", "apiKey", "token", "secret", "password":
			// 导出的桌搭包严禁携带敏感凭据或命令字段
			continue
		case "target", "folder":
			if s, ok := v.(string); ok && isDangerousLocalPath(s) {
				continue
			}
		}
		out[k] = v
	}
	if len(out) == 0 {
		return nil
	}
	return out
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
		normSize, sizeErr := sanitizeSize(size)
		if sizeErr != nil {
			return nil, DeckFile{}, fmt.Errorf("导出第 %d 个小组件（%s）失败：%w", idx+1, kind, sizeErr)
		}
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
			Size:     normSize,
			Material: sanitizeMaterial(mat),
			Opacity:  opacity,
			Scale:    scale,
		}
		if st, ok := m["style"].(string); ok && strings.TrimSpace(st) != "" {
			entry.Style = strings.TrimSpace(st)
		}
		if dp, ok := m["displayPosition"].(string); ok && strings.TrimSpace(dp) != "" {
			entry.DisplayPosition = strings.TrimSpace(dp)
		}
		if xv, okX := m["x"].(float64); okX {
			if yv, okY := m["y"].(float64); okY {
				xi, yi := int(xv), int(yv)
				if isValidCoord(xi) && isValidCoord(yi) {
					entry.X = xi
					entry.Y = yi
					entry.HasCoords = true
				}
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
		if hd, ok := m["hidden"].(bool); ok {
			entry.Hidden = hd
		}
		if cfg, ok := m["config"].(map[string]any); ok {
			entry.Config = sanitizeWidgetConfig(cfg)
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
	raw = stripUTF8BOM(raw)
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
		normSize, sizeErr := sanitizeSize(w.Size)
		if sizeErr != nil {
			return DeckFile{}, fmt.Errorf("第 %d 个小组件（%s）尺寸无效：%w", i+1, w.Kind, sizeErr)
		}
		w.Size = normSize
		w.Style = strings.TrimSpace(w.Style)
		w.DisplayPosition = strings.TrimSpace(w.DisplayPosition)
		w.Material = sanitizeMaterial(w.Material)
		if w.HasCoords && (!isValidCoord(w.X) || !isValidCoord(w.Y)) {
			return DeckFile{}, fmt.Errorf("第 %d 个小组件（%s）坐标超出多屏合法范围：(%d, %d)", i+1, w.Kind, w.X, w.Y)
		}
		if w.Opacity < 0.05 || w.Opacity > 1.0 {
			w.Opacity = 1.0
		}
		if w.Scale < 0.75 || w.Scale > 2.0 {
			w.Scale = 1.0
		}
		w.Config = sanitizeWidgetConfig(w.Config)
	}
	return deck, nil
}

// ToWidgetAddPayloads converts a validated DeckFile into normalized widgetAdd IPC payloads.
// Optional existingStackIDs prevents stackId collisions when appending the same or another deck repeatedly.
func (d DeckFile) ToWidgetAddPayloads(existingIDs map[string]bool, existingStackIDs ...map[string]bool) []map[string]any {
	used := make(map[string]bool, len(existingIDs)+len(d.Widgets))
	for k, v := range existingIDs {
		if v {
			used[k] = true
		}
	}
	usedStacks := make(map[string]bool)
	for _, sMap := range existingStackIDs {
		for k, v := range sMap {
			if v {
				usedStacks[k] = true
			}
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
			"hidden":   w.Hidden,
			"locked":   w.Locked,
		}
		if w.Style != "" {
			item["style"] = w.Style
		}
		if w.DisplayPosition != "" {
			item["displayPosition"] = w.DisplayPosition
		}
		if w.HasCoords {
			item["x"] = w.X
			item["y"] = w.Y
		}
		if w.StackID != "" {
			mapped, ok := stackRemap[w.StackID]
			if !ok {
				baseIdx := len(stackRemap) + 1
				mapped = fmt.Sprintf("stack-%s-%d", d.ID, baseIdx)
				for suffix := 2; usedStacks[mapped]; suffix++ {
					mapped = fmt.Sprintf("stack-%s-%d-%d", d.ID, baseIdx, suffix)
				}
				stackRemap[w.StackID] = mapped
				usedStacks[mapped] = true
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
	raw = stripUTF8BOM(raw)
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
