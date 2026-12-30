// Package widgetstudio 提供「点屿组件工坊」跨平台核心引擎：
// 支持 BYOK（OpenAI 兼容 / DeepSeek / Ollama / Anthropic）自然语言生成声明式原生小组件、
// Schema v1 能力沙箱校验、一键 AI 自动修复闭环、本地工作区草稿存储与 .dotisle-widget 导出。
package widgetstudio

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/netip"
	"net/url"
	"os"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
	"time"

	"dotisle/settings/widgetdeck"
)

const (
	// ProviderOpenAICompatible 兼容 OpenAI / DeepSeek / 通义 / Ollama / LM Studio 等 /chat/completions 接口。
	ProviderOpenAICompatible = "openai_compatible"
	// ProviderAnthropic 兼容 Anthropic /v1/messages 接口。
	ProviderAnthropic = "anthropic"

	maxHTTPResponseBytes = 512 * 1024
	maxSpecBytes         = 64 * 1024
	maxNodeDepth         = 12
	maxNodeCount         = 128
	defaultTimeoutSec    = 45
)

// ProviderConfig 保存 BYOK 模型服务连接配置（仅存本地私有配置，绝不写入分享包）。
type ProviderConfig struct {
	Provider   string `json:"provider"`
	BaseURL    string `json:"baseUrl"`
	APIKey     string `json:"apiKey"`
	Model      string `json:"model"`
	TimeoutSec int    `json:"timeoutSec,omitempty"`
}

// DefaultProviderConfig 返回默认 BYOK 配置。
func DefaultProviderConfig() ProviderConfig {
	return ProviderConfig{
		Provider:   ProviderOpenAICompatible,
		BaseURL:    "https://api.openai.com/v1",
		Model:      "gpt-4o-mini",
		TimeoutSec: defaultTimeoutSec,
	}
}

// Normalize 规范化默认值与尾部斜杠。
func (c ProviderConfig) Normalize() ProviderConfig {
	out := c
	out.Provider = strings.TrimSpace(strings.ToLower(out.Provider))
	if out.Provider != ProviderAnthropic {
		out.Provider = ProviderOpenAICompatible
	}
	out.BaseURL = strings.TrimRight(strings.TrimSpace(out.BaseURL), "/")
	if out.BaseURL == "" {
		if out.Provider == ProviderAnthropic {
			out.BaseURL = "https://api.anthropic.com"
		} else {
			out.BaseURL = "https://api.openai.com/v1"
		}
	}
	out.Model = strings.TrimSpace(out.Model)
	if out.Model == "" {
		if out.Provider == ProviderAnthropic {
			out.Model = "claude-3-5-sonnet-latest"
		} else {
			out.Model = "gpt-4o-mini"
		}
	}
	out.APIKey = strings.TrimSpace(out.APIKey)
	if out.TimeoutSec <= 0 || out.TimeoutSec > 180 {
		out.TimeoutSec = defaultTimeoutSec
	}
	return out
}

var cgnatPrefix = netip.MustParsePrefix("100.64.0.0/10")

func isExplicitLoopbackHost(host string) bool {
	return host == "127.0.0.1" || host == "localhost" || host == "::1"
}

func isBlockedRemoteAddr(addr netip.Addr) bool {
	if !addr.IsValid() {
		return true
	}
	if addr.Is4In6() {
		return true
	}
	unmapped := addr.Unmap()
	if !unmapped.IsGlobalUnicast() || unmapped.IsPrivate() || unmapped.IsLoopback() ||
		unmapped.IsLinkLocalUnicast() || unmapped.IsLinkLocalMulticast() ||
		unmapped.IsMulticast() || unmapped.IsUnspecified() || unmapped.IsInterfaceLocalMulticast() {
		return true
	}
	if unmapped.Is4() && cgnatPrefix.Contains(unmapped) {
		return true
	}
	return false
}

// isNonCanonicalNumericIP 拦截十进制整数、八进制、十六进制或缩写点分 IPv4 绕过形式（如 0x7f000001、2130706433、0177.0.0.1、127.1）。
func isNonCanonicalNumericIP(host string) bool {
	if host == "" {
		return false
	}
	parts := strings.Split(host, ".")
	if len(parts) == 0 || len(parts) > 4 {
		return false
	}
	for _, p := range parts {
		if p == "" {
			return false
		}
		if strings.HasPrefix(p, "0x") || strings.HasPrefix(p, "0X") {
			if len(p) == 2 {
				return false
			}
			for i := 2; i < len(p); i++ {
				c := p[i]
				if !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
					return false
				}
			}
			continue
		}
		for i := 0; i < len(p); i++ {
			if p[i] < '0' || p[i] > '9' {
				return false
			}
		}
	}
	return true
}

func isBlockedRemoteHostname(host string) bool {
	if host == "" || host == "localhost" {
		return true
	}
	for _, suf := range []string{".localhost", ".local", ".internal", ".lan", ".home", ".arpa"} {
		if strings.HasSuffix(host, suf) {
			return true
		}
	}
	if addr, err := netip.ParseAddr(host); err == nil {
		return isBlockedRemoteAddr(addr)
	}
	if isNonCanonicalNumericIP(host) {
		return true
	}
	return false
}

// ValidateEndpoint 校验模型服务端点合法性（仅允许公网 https 或显式本机回环 http）。
func (c ProviderConfig) ValidateEndpoint() error {
	cfg := c.Normalize()
	for i := 0; i < len(cfg.BaseURL); i++ {
		if cfg.BaseURL[i] <= 0x20 || cfg.BaseURL[i] == 0x7f {
			return errors.New("API 地址包含非法空白或控制字符")
		}
	}
	u, err := url.Parse(cfg.BaseURL)
	if err != nil || u.Host == "" {
		return errors.New("API 地址格式无效，请填写完整的 http(s):// 地址")
	}
	if u.User != nil {
		return errors.New("出于安全考虑，API 地址禁止包含用户名或密码（userinfo）")
	}
	if u.RawQuery != "" || strings.Contains(cfg.BaseURL, "?") {
		return errors.New("出于安全考虑，API 地址禁止包含查询参数")
	}
	if u.Fragment != "" || strings.Contains(cfg.BaseURL, "#") {
		return errors.New("出于安全考虑，API 地址禁止包含片段标识（#）")
	}
	scheme := strings.ToLower(u.Scheme)
	host := strings.ToLower(strings.TrimSuffix(u.Hostname(), "."))
	if host == "" {
		return errors.New("API 地址缺少有效主机名")
	}
	switch scheme {
	case "https":
		if isBlockedRemoteHostname(host) {
			return errors.New("出于安全考虑，HTTPS 模型端点禁止指向回环、私网、链路本地、云元数据或内网保留地址")
		}
		return nil
	case "http":
		if isExplicitLoopbackHost(host) {
			return nil
		}
		return errors.New("出于安全考虑，非本机回环地址必须使用 HTTPS")
	default:
		return errors.New("API 地址仅支持 https 或本机回环 http 协议")
	}
}

// ValidationIssue 描述单条声明式组件规范或能力沙箱诊断。
type ValidationIssue struct {
	Code      string `json:"code"`
	Path      string `json:"path"`
	MessageZh string `json:"messageZh"`
}

// ParsedSpecSummary 提取声明式组件的元数据与审计摘要。
type ParsedSpecSummary struct {
	ID             string                  `json:"id"`
	Name           string                  `json:"name"`
	Description    string                  `json:"description"`
	SupportedSizes []string                `json:"supportedSizes"`
	NodeCount      int                     `json:"nodeCount"`
	ActionCount    int                     `json:"actionCount"`
	Audit          widgetdeck.SandboxAudit `json:"audit"`
}

// DraftRecord 表示工坊工作区中的一条可保存草稿。
type DraftRecord struct {
	ID          string `json:"id"`
	Name        string `json:"name"`
	Description string `json:"description"`
	Prompt      string `json:"prompt"`
	Size        string `json:"size"`
	SpecJSON    string `json:"specJson"`
	UpdatedAt   string `json:"updatedAt"`
}

// GenerateResult 封装 AI 生成或自动修复的完整结果。
type GenerateResult struct {
	SpecJSON  string             `json:"specJson"`
	Summary   *ParsedSpecSummary `json:"summary,omitempty"`
	Issues    []ValidationIssue  `json:"issues,omitempty"`
	Repaired  bool               `json:"repaired"`
	Attempts  int                `json:"attempts"`
	RawOutput string             `json:"rawOutput,omitempty"`
}

// StarterTemplate 表示内置精选模板，支持一键载入、微调与安装。
type StarterTemplate struct {
	ID          string
	Name        string
	Description string
	DefaultSize string
	PromptHint  string
	SpecJSON    string
}

var allowedNodeTypes = map[string]struct{}{
	"column": {}, "row": {}, "box": {}, "spacer": {}, "divider": {},
	"text": {}, "icon": {}, "ring": {}, "progressBar": {},
	"sparkline": {}, "heatmap": {}, "button": {}, "badge": {},
}

var allowedActionOps = map[string]struct{}{
	"increment": {}, "decrement": {}, "set": {}, "toggle": {}, "reset": {}, "resetDaily": {},
}

// BuiltinTemplates 返回 3 个可直接安装或二创的 DotIsle Schema v1 精选声明式模板。
func BuiltinTemplates() []StarterTemplate {
	return []StarterTemplate{
		{
			ID:          "tpl-water-tracker",
			Name:        "每日喝水打卡",
			Description: "环形进度条 + 一键 +1 杯与重置按钮，支持点击实时记录饮水目标",
			DefaultSize: "medium",
			PromptHint:  "帮我做一个每日喝水打卡组件，目标 8 杯，带环形进度和 +1 杯 / 重置按钮",
			SpecJSON: `{
  "schemaVersion": 1,
  "id": "dotisle-water-tracker",
  "name": "每日喝水打卡",
  "description": "跟踪每日饮水进度，支持点击 +1 杯与一键重置",
  "version": "1.0.0",
  "supportedSizes": ["2x2", "4x2"],
  "permissions": {
    "allowedHosts": [],
    "allowSystemMetrics": false,
    "allowOpenUrl": false
  },
  "settings": [
    {"key": "goal", "label": "每日目标杯数", "type": "number", "default": 8, "min": 1, "max": 20}
  ],
  "initialState": {
    "cups": 3
  },
  "actions": {
    "addCup": {"op": "increment", "stateKey": "cups", "step": 1, "min": 0, "max": 20},
    "resetCup": {"op": "reset", "stateKey": "cups"}
  },
  "layouts": {
    "2x2": {
      "type": "column",
      "pad": 14,
      "gap": 8,
      "justify": "between",
      "children": [
        {
          "type": "row",
          "align": "center",
          "justify": "between",
          "children": [
            {"type": "text", "text": "每日喝水", "fontSize": 13, "fontWeight": 700, "color": "primary"},
            {"type": "badge", "text": "{{state.cups}}/{{settings.goal}}", "color": "blue"}
          ]
        },
        {"type": "ring", "width": 72, "thickness": 7, "color": "blue", "value": "ratio(state.cups, settings.goal)", "label": "{{state.cups}}杯"},
        {"type": "button", "text": "+1 杯", "color": "blue", "action": "addCup"}
      ]
    },
    "4x2": {
      "type": "row",
      "pad": 16,
      "gap": 16,
      "align": "center",
      "children": [
        {"type": "ring", "width": 98, "thickness": 9, "color": "blue", "value": "ratio(state.cups, settings.goal)", "label": "{{state.cups}}/{{settings.goal}}"},
        {
          "type": "column",
          "grow": 1,
          "gap": 8,
          "children": [
            {"type": "text", "text": "每日喝水打卡", "fontSize": 15, "fontWeight": 700, "color": "primary"},
            {"type": "text", "text": "今日已完成 {{state.cups}} / {{settings.goal}} 杯", "fontSize": 12, "fontWeight": 500, "color": "secondary"},
            {
              "type": "row",
              "gap": 8,
              "children": [
                {"type": "button", "text": "+1 杯", "color": "blue", "action": "addCup"},
                {"type": "button", "text": "重置", "color": "secondary", "action": "resetCup"}
              ]
            }
          ]
        }
      ]
    }
  }
}`,
		},
		{
			ID:          "tpl-sprint-focus",
			Name:        "冲刺任务进度条",
			Description: "展示当前冲刺完成度与一键推进/状态切换，适配 2×2 与 4×2 卡片",
			DefaultSize: "medium",
			PromptHint:  "做一个版本冲刺进度卡，显示已完成任务数、进度条和推进按钮",
			SpecJSON: `{
  "schemaVersion": 1,
  "id": "dotisle-sprint-focus",
  "name": "冲刺任务进度条",
  "description": "实时记录迭代里程碑推进进度",
  "version": "1.0.0",
  "supportedSizes": ["2x2", "4x2"],
  "permissions": {
    "allowedHosts": [],
    "allowSystemMetrics": true,
    "allowOpenUrl": false
  },
  "settings": [
    {"key": "total", "label": "里程碑总数", "type": "number", "default": 10, "min": 1, "max": 100}
  ],
  "initialState": {
    "done": 6
  },
  "actions": {
    "advance": {"op": "increment", "stateKey": "done", "step": 1, "min": 0, "max": 100},
    "stepBack": {"op": "decrement", "stateKey": "done", "step": 1, "min": 0, "max": 100}
  },
  "layouts": {
    "4x2": {
      "type": "column",
      "pad": 16,
      "gap": 10,
      "justify": "between",
      "children": [
        {
          "type": "row",
          "align": "center",
          "justify": "between",
          "children": [
            {"type": "text", "text": "版本冲刺进度", "fontSize": 15, "fontWeight": 700, "color": "primary"},
            {"type": "badge", "text": "{{state.done}} / {{settings.total}}", "color": "green"}
          ]
        },
        {"type": "progressBar", "height": 10, "color": "green", "value": "ratio(state.done, settings.total)"},
        {
          "type": "row",
          "align": "center",
          "justify": "between",
          "children": [
            {"type": "text", "text": "当前时间 {{time.HH}}:{{time.MM}}", "fontSize": 12, "color": "muted"},
            {
              "type": "row",
              "gap": 8,
              "children": [
                {"type": "button", "text": "-1", "color": "secondary", "action": "stepBack"},
                {"type": "button", "text": "完成 +1", "color": "green", "action": "advance"}
              ]
            }
          ]
        }
      ]
    },
    "2x2": {
      "type": "column",
      "pad": 14,
      "gap": 8,
      "justify": "between",
      "children": [
        {"type": "text", "text": "冲刺进度", "fontSize": 13, "fontWeight": 700, "color": "primary"},
        {"type": "text", "text": "{{state.done}}/{{settings.total}}", "fontSize": 24, "fontWeight": 700, "color": "green"},
        {"type": "progressBar", "height": 8, "color": "green", "value": "ratio(state.done, settings.total)"},
        {"type": "button", "text": "完成 +1", "color": "green", "action": "advance"}
      ]
    }
  }
}`,
		},
		{
			ID:          "tpl-dev-heatmap",
			Name:        "开发者提交热力图",
			Description: "28 格原生 Skia 贡献热力图 + 今日提交计数器，自动融入液态玻璃材质",
			DefaultSize: "medium",
			PromptHint:  "做一个开发者提交热力图组件，展示 28 天活跃方块和今日提交 +1 按钮",
			SpecJSON: `{
  "schemaVersion": 1,
  "id": "dotisle-dev-heatmap",
  "name": "开发者提交热力图",
  "description": "展示 4 周提交节奏并记录今日提交数",
  "version": "1.0.0",
  "supportedSizes": ["4x2", "4x4"],
  "permissions": {
    "allowedHosts": [],
    "allowSystemMetrics": false,
    "allowOpenUrl": false
  },
  "initialState": {
    "commits": 4
  },
  "actions": {
    "logCommit": {"op": "increment", "stateKey": "commits", "step": 1, "min": 0, "max": 99}
  },
  "layouts": {
    "4x2": {
      "type": "column",
      "pad": 16,
      "gap": 10,
      "justify": "between",
      "children": [
        {
          "type": "row",
          "align": "center",
          "justify": "between",
          "children": [
            {"type": "text", "text": "代码提交热力图", "fontSize": 14, "fontWeight": 700, "color": "primary"},
            {"type": "badge", "text": "今日 {{state.commits}} 次", "color": "green"}
          ]
        },
        {
          "type": "heatmap",
          "height": 56,
          "color": "green",
          "series": [0.2, 0.5, 0.8, 0.3, 0.9, 0.6, 0.4, 0.1, 0.7, 0.9, 0.5, 0.8, 0.4, 0.2, 0.6, 0.8, 1.0, 0.7, 0.5, 0.3, 0.9, 0.4, 0.6, 0.8, 0.9, 0.7, 0.8, 1.0]
        },
        {
          "type": "row",
          "align": "center",
          "justify": "between",
          "children": [
            {"type": "text", "text": "{{time.date}}", "fontSize": 11, "color": "muted"},
            {"type": "button", "text": "+1 提交", "color": "green", "action": "logCommit"}
          ]
        }
      ]
    }
  }
}`,
		},
	}
}

// BuildSystemPrompt 生成面向大模型的 DotIsle Declarative Schema v1 系统提示词。
func BuildSystemPrompt() string {
	return `你是「点屿（DotIsle）」原生桌面小组件设计师。你只输出严格合法的 JSON 对象（不要输出任何 Markdown 解释文字）。

必须严格遵守 DotIsle Declarative Widget Schema v1：
1. 顶层字段：
   - "schemaVersion": 1（必填）
   - "id": 小写字母/数字/连字符，长度 2..64（如 "my-focus-card"）
   - "name": 简短中文标题（如 "每日喝水打卡"）
   - "description": 一句话说明
   - "supportedSizes": ["2x2", "4x2"]（可选 "4x4"）
   - "permissions": {"allowedHosts": [], "allowSystemMetrics": false, "allowOpenUrl": false}
     （allowedHosts 仅允许公开 HTTPS 域名，禁止 IP、localhost、通配符、内网域）
   - "settings": [{"key":"goal","label":"目标","type":"number","default":8,"min":1,"max":20}]（可选）
   - "initialState": {"cups": 0}（可选，仅支持标量：number/string/boolean）
   - "actions": {"addCup": {"op":"increment","stateKey":"cups","step":1,"min":0,"max":20}}
     支持的 op：increment / decrement / set / toggle / reset / resetDaily
   - "layouts": {"2x2": <Node>, "4x2": <Node>}（至少提供一个布局）
2. 节点原语（type 仅允许以下 13 种，严禁 HTML/JS/WebView）：
   column, row, box, spacer, divider, text, icon, ring, progressBar, sparkline, heatmap, button, badge
3. 节点常用字段：
   pad, gap, width, height, grow, radius, align(start/center/end/stretch), justify(start/center/end/between/around/evenly),
   text, label, icon(drop/sun/moon/clock/check/music/bolt/spark), color(blue/green/amber/red/purple/primary/secondary/muted/#RRGGBB),
   bg(tile/pill/#RRGGBB), fontSize(8..72), fontWeight(400..800), thickness(2..24),
   value(如 "ratio(state.cups, settings.goal)" 或数字), series(数字数组), action(对应 actions 中的键), children(数组)。
4. 模板插值：
   {{state.<key>}}、{{settings.<key>}}、{{time.date}}、{{time.HH}}、{{time.MM}}、{{metrics.cpu}}、{{metrics.mem}}、{{metrics.gpu}}、{{metrics.battery}}（使用 metrics 需 allowSystemMetrics=true）。
5. 约束：节点总深度 <= 12，节点总数 <= 128，文案统一规范简体中文。`
}

// ExtractJSONSpec 从模型回复中剥离 Markdown 代码块并提取首个完整 JSON 对象。
func ExtractJSONSpec(raw string) (string, error) {
	s := strings.TrimSpace(raw)
	if s == "" {
		return "", errors.New("模型返回内容为空")
	}
	if strings.Contains(s, "```") {
		if idx := strings.Index(s, "```json"); idx >= 0 {
			s = s[idx+len("```json"):]
		} else if idx := strings.Index(s, "```"); idx >= 0 {
			s = s[idx+3:]
		}
		if end := strings.Index(s, "```"); end >= 0 {
			s = s[:end]
		}
		s = strings.TrimSpace(s)
	}
	start := strings.IndexByte(s, '{')
	if start < 0 {
		return "", errors.New("模型返回中未找到 JSON 对象")
	}
	depth := 0
	inStr := false
	escaped := false
	for i := start; i < len(s); i++ {
		c := s[i]
		if inStr {
			if escaped {
				escaped = false
				continue
			}
			if c == '\\' {
				escaped = true
			} else if c == '"' {
				inStr = false
			}
			continue
		}
		switch c {
		case '"':
			inStr = true
		case '{':
			depth++
		case '}':
			depth--
			if depth == 0 {
				candidate := strings.TrimSpace(s[start : i+1])
				var pretty bytes.Buffer
				if err := json.Indent(&pretty, []byte(candidate), "", "  "); err != nil {
					return "", fmt.Errorf("JSON 语法无效：%w", err)
				}
				return pretty.String(), nil
			}
		}
	}
	return "", errors.New("JSON 对象括号未闭合，可能已被截断")
}

// ValidateSpec 对声明式组件 JSON 执行与 C++ 内核一致的 Schema v1 与能力沙箱校验。
func ValidateSpec(specJSON string) (*ParsedSpecSummary, []ValidationIssue) {
	var issues []ValidationIssue
	trimmed := strings.TrimSpace(specJSON)
	if trimmed == "" || len(trimmed) > maxSpecBytes {
		return nil, []ValidationIssue{{
			Code:      "SPEC_SIZE_INVALID",
			Path:      "$",
			MessageZh: "声明式组件描述为空或超过 64 KiB 上限",
		}}
	}
	var root map[string]any
	if err := json.Unmarshal([]byte(trimmed), &root); err != nil {
		return nil, []ValidationIssue{{
			Code:      "JSON_SYNTAX_ERROR",
			Path:      "$",
			MessageZh: "JSON 解析失败：" + err.Error(),
		}}
	}

	if v, ok := asNumber(root["schemaVersion"]); !ok || int(v) != 1 {
		issues = append(issues, ValidationIssue{
			Code:      "UNSUPPORTED_SCHEMA",
			Path:      "$.schemaVersion",
			MessageZh: "仅支持 schemaVersion = 1 的声明式组件规范",
		})
	}
	id := strings.TrimSpace(asString(root["id"]))
	if !isSafeID(id) {
		issues = append(issues, ValidationIssue{
			Code:      "INVALID_ID",
			Path:      "$.id",
			MessageZh: "组件 id 须为 2..64 位字母、数字、连字符或下划线",
		})
	}
	name := strings.TrimSpace(asString(root["name"]))
	if name == "" || len(name) > 80 {
		issues = append(issues, ValidationIssue{
			Code:      "INVALID_NAME",
			Path:      "$.name",
			MessageZh: "组件 name 不能为空且不超过 80 字节",
		})
	}

	audit, auditErr := widgetdeck.AuditWidgetSpec(root)
	if auditErr != nil {
		issues = append(issues, ValidationIssue{
			Code:      "SANDBOX_VIOLATION",
			Path:      "$.permissions",
			MessageZh: auditErr.Error(),
		})
	}

	// 校验动作表
	actionCount := 0
	if rawActions, ok := root["actions"].(map[string]any); ok {
		for aid, av := range rawActions {
			ao, ok := av.(map[string]any)
			if !ok {
				issues = append(issues, ValidationIssue{
					Code:      "ACTION_NOT_OBJECT",
					Path:      "$.actions." + aid,
					MessageZh: "动作定义必须是 JSON 对象",
				})
				continue
			}
			op := strings.TrimSpace(asString(ao["op"]))
			if _, valid := allowedActionOps[op]; !valid {
				issues = append(issues, ValidationIssue{
					Code:      "UNKNOWN_ACTION_OP",
					Path:      "$.actions." + aid + ".op",
					MessageZh: "不支持的交互动作类型：" + op,
				})
			}
			if strings.TrimSpace(asString(ao["stateKey"])) == "" {
				issues = append(issues, ValidationIssue{
					Code:      "MISSING_STATE_KEY",
					Path:      "$.actions." + aid + ".stateKey",
					MessageZh: "交互动作缺少 stateKey 字段",
				})
			}
			actionCount++
		}
	}

	// 校验布局树
	totalNodes := 0
	layoutCount := 0
	if layouts, ok := root["layouts"].(map[string]any); ok && len(layouts) > 0 {
		keys := make([]string, 0, len(layouts))
		for k := range layouts {
			keys = append(keys, k)
		}
		slices.Sort(keys)
		for _, k := range keys {
			validateNode(layouts[k], "$.layouts."+k, 1, &totalNodes, &issues)
			layoutCount++
		}
	} else if single, ok := root["layout"]; ok {
		validateNode(single, "$.layout", 1, &totalNodes, &issues)
		layoutCount = 1
	}
	if layoutCount == 0 {
		issues = append(issues, ValidationIssue{
			Code:      "MISSING_LAYOUT",
			Path:      "$.layouts",
			MessageZh: "至少需要提供一个布局节点（layout 或 layouts）",
		})
	}

	var sizes []string
	if rawSizes, ok := root["supportedSizes"].([]any); ok {
		for _, item := range rawSizes {
			if s := strings.TrimSpace(asString(item)); s != "" {
				sizes = append(sizes, s)
			}
		}
	}
	if len(sizes) == 0 {
		sizes = []string{"2x2", "4x2"}
	}

	summary := &ParsedSpecSummary{
		ID:             id,
		Name:           name,
		Description:    strings.TrimSpace(asString(root["description"])),
		SupportedSizes: sizes,
		NodeCount:      totalNodes,
		ActionCount:    actionCount,
		Audit:          audit,
	}
	if len(issues) > 0 {
		return summary, issues
	}
	return summary, nil
}

func validateNode(raw any, path string, depth int, totalNodes *int, issues *[]ValidationIssue) {
	if depth > maxNodeDepth {
		*issues = append(*issues, ValidationIssue{
			Code:      "NODE_DEPTH_EXCEEDED",
			Path:      path,
			MessageZh: "组件节点嵌套深度超出安全上限（12 层）",
		})
		return
	}
	*totalNodes++
	if *totalNodes > maxNodeCount {
		*issues = append(*issues, ValidationIssue{
			Code:      "NODE_COUNT_EXCEEDED",
			Path:      path,
			MessageZh: "组件节点总数超出安全上限（128 个）",
		})
		return
	}
	obj, ok := raw.(map[string]any)
	if !ok {
		*issues = append(*issues, ValidationIssue{
			Code:      "NODE_NOT_OBJECT",
			Path:      path,
			MessageZh: "布局节点必须是 JSON 对象",
		})
		return
	}
	typ := strings.TrimSpace(asString(obj["type"]))
	if _, valid := allowedNodeTypes[typ]; !valid {
		*issues = append(*issues, ValidationIssue{
			Code:      "UNKNOWN_NODE_TYPE",
			Path:      path + ".type",
			MessageZh: "不支持的原生声明式组件原语：" + typ,
		})
		return
	}
	for _, exprField := range []string{"value", "max"} {
		if rawExpr, ok := obj[exprField].(string); ok && rawExpr != "" {
			if !widgetdeck.IsSafeNumericExpr(rawExpr) {
				*issues = append(*issues, ValidationIssue{
					Code:      "EXPR_TOO_COMPLEX",
					Path:      path + "." + exprField,
					MessageZh: "数值表达式长度超过 256 字节或嵌套深度超过 16 层安全上限",
				})
			}
		}
	}
	if rawChildren, exists := obj["children"]; exists {
		arr, ok := rawChildren.([]any)
		if !ok {
			*issues = append(*issues, ValidationIssue{
				Code:      "CHILDREN_NOT_ARRAY",
				Path:      path + ".children",
				MessageZh: "children 必须是数组",
			})
			return
		}
		for i, ch := range arr {
			validateNode(ch, fmt.Sprintf("%s.children[%d]", path, i), depth+1, totalNodes, issues)
		}
	}
}

// GenerateWidget 使用 BYOK 模型生成声明式原生小组件；若首次输出未通过校验，自动追加一轮修复请求。
func GenerateWidget(
	ctx context.Context,
	client *http.Client,
	cfg ProviderConfig,
	userPrompt string,
	currentSpecJSON string,
) (GenerateResult, error) {
	cfg = cfg.Normalize()
	if err := cfg.ValidateEndpoint(); err != nil {
		return GenerateResult{}, err
	}
	prompt := strings.TrimSpace(userPrompt)
	if prompt == "" {
		return GenerateResult{}, errors.New("请先输入你想创建的小组件描述")
	}

	userMsg := "请根据以下需求生成 DotIsle Schema v1 声明式桌面小组件 JSON：\n" + prompt
	if strings.TrimSpace(currentSpecJSON) != "" {
		userMsg += "\n\n可参考或在此现有草稿基础上修改：\n" + strings.TrimSpace(currentSpecJSON)
	}

	raw, err := invokeModel(ctx, client, cfg, BuildSystemPrompt(), userMsg)
	if err != nil {
		return GenerateResult{}, err
	}
	res := GenerateResult{Attempts: 1, RawOutput: raw}
	specJSON, extractErr := ExtractJSONSpec(raw)
	if extractErr == nil {
		summary, issues := ValidateSpec(specJSON)
		res.SpecJSON = specJSON
		res.Summary = summary
		res.Issues = issues
		if len(issues) == 0 {
			return res, nil
		}
	} else {
		res.Issues = []ValidationIssue{{
			Code:      "EXTRACT_FAILED",
			Path:      "$",
			MessageZh: extractErr.Error(),
		}}
	}

	// 自动进入一轮 AI 修复闭环
	repaired, repairErr := RepairWidget(ctx, client, cfg, firstNonEmpty(specJSON, raw), res.Issues)
	if repairErr != nil {
		return res, nil
	}
	repaired.Attempts = 2
	repaired.Repaired = len(repaired.Issues) == 0
	return repaired, nil
}

// RepairWidget 将当前草稿与校验错误反馈给大模型，请求一键修复为合法的 Schema v1 JSON。
func RepairWidget(
	ctx context.Context,
	client *http.Client,
	cfg ProviderConfig,
	brokenSpec string,
	issues []ValidationIssue,
) (GenerateResult, error) {
	cfg = cfg.Normalize()
	if err := cfg.ValidateEndpoint(); err != nil {
		return GenerateResult{}, err
	}
	var sb strings.Builder
	sb.WriteString("请修复下面这份 DotIsle Schema v1 小组件 JSON，使其通过全部规范与沙箱检查，只输出修复后的纯 JSON：\n\n校验报错列表：\n")
	if len(issues) == 0 {
		sb.WriteString("- 请检查语法与必填字段（schemaVersion=1, id, name, layouts）。\n")
	} else {
		for _, iss := range issues {
			sb.WriteString(fmt.Sprintf("- [%s] %s: %s\n", iss.Code, iss.Path, iss.MessageZh))
		}
	}
	sb.WriteString("\n待修复内容：\n")
	sb.WriteString(strings.TrimSpace(brokenSpec))

	raw, err := invokeModel(ctx, client, cfg, BuildSystemPrompt(), sb.String())
	if err != nil {
		return GenerateResult{}, err
	}
	res := GenerateResult{Attempts: 1, RawOutput: raw}
	specJSON, extractErr := ExtractJSONSpec(raw)
	if extractErr != nil {
		res.Issues = []ValidationIssue{{
			Code:      "EXTRACT_FAILED",
			Path:      "$",
			MessageZh: extractErr.Error(),
		}}
		return res, nil
	}
	summary, nextIssues := ValidateSpec(specJSON)
	res.SpecJSON = specJSON
	res.Summary = summary
	res.Issues = nextIssues
	res.Repaired = len(nextIssues) == 0
	return res, nil
}

func newProtectedModelTransport(allowLoopbackOnly bool) *http.Transport {
	base, ok := http.DefaultTransport.(*http.Transport)
	var tr *http.Transport
	if ok {
		tr = base.Clone()
	} else {
		tr = &http.Transport{}
	}
	dialer := &net.Dialer{
		Timeout:   15 * time.Second,
		KeepAlive: 30 * time.Second,
	}
	tr.DialContext = func(ctx context.Context, network, addr string) (net.Conn, error) {
		host, port, err := net.SplitHostPort(addr)
		if err != nil {
			return nil, fmt.Errorf("解析模型端点地址失败：%w", err)
		}
		cleanHost := strings.ToLower(strings.TrimSuffix(host, "."))
		var addrs []netip.Addr
		if ip, parseErr := netip.ParseAddr(cleanHost); parseErr == nil {
			addrs = []netip.Addr{ip}
		} else {
			resolved, lookupErr := net.DefaultResolver.LookupNetIP(ctx, "ip", cleanHost)
			if lookupErr != nil {
				return nil, lookupErr
			}
			if len(resolved) == 0 {
				return nil, errors.New("模型服务端点域名未解析到任何有效 IP 地址")
			}
			addrs = resolved
		}
		for _, ip := range addrs {
			if allowLoopbackOnly {
				if ip.Is4In6() || !ip.Unmap().IsLoopback() {
					return nil, errors.New("本地模型端点仅允许连接到本机回环地址")
				}
			} else {
				if isBlockedRemoteAddr(ip) {
					return nil, errors.New("模型服务端点解析到受限内网、回环或云元数据地址，已阻断连接")
				}
			}
		}
		var lastErr error
		for _, ip := range addrs {
			conn, dialErr := dialer.DialContext(ctx, network, net.JoinHostPort(ip.Unmap().String(), port))
			if dialErr == nil {
				return conn, nil
			}
			lastErr = dialErr
		}
		if lastErr == nil {
			lastErr = errors.New("无法连接到模型服务端点")
		}
		return nil, lastErr
	}
	return tr
}

func buildProtectedHTTPClient(client *http.Client, cfg ProviderConfig) (*http.Client, error) {
	u, err := url.Parse(cfg.BaseURL)
	if err != nil {
		return nil, err
	}
	isLocalLoopback := strings.EqualFold(u.Scheme, "http") && isExplicitLoopbackHost(strings.ToLower(strings.TrimSuffix(u.Hostname(), ".")))

	var effective http.Client
	if client != nil {
		effective = *client
	} else {
		effective = http.Client{
			Timeout:   time.Duration(cfg.TimeoutSec) * time.Second,
			Transport: newProtectedModelTransport(isLocalLoopback),
		}
	}
	effective.CheckRedirect = func(req *http.Request, via []*http.Request) error {
		return http.ErrUseLastResponse
	}
	return &effective, nil
}

func invokeModel(ctx context.Context, client *http.Client, cfg ProviderConfig, systemPrompt, userPrompt string) (string, error) {
	effectiveClient, err := buildProtectedHTTPClient(client, cfg)
	if err != nil {
		return "", err
	}
	var endpoint string
	var payload []byte

	if cfg.Provider == ProviderAnthropic {
		endpoint = cfg.BaseURL + "/v1/messages"
		if strings.HasSuffix(cfg.BaseURL, "/v1") {
			endpoint = cfg.BaseURL + "/messages"
		}
		body := map[string]any{
			"model":       cfg.Model,
			"max_tokens":  2048,
			"temperature": 0.2,
			"system":      systemPrompt,
			"messages": []map[string]string{
				{"role": "user", "content": userPrompt},
			},
		}
		payload, err = json.Marshal(body)
	} else {
		endpoint = cfg.BaseURL + "/chat/completions"
		body := map[string]any{
			"model":       cfg.Model,
			"temperature": 0.2,
			"messages": []map[string]string{
				{"role": "system", "content": systemPrompt},
				{"role": "user", "content": userPrompt},
			},
		}
		payload, err = json.Marshal(body)
	}
	if err != nil {
		return "", err
	}

	req, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, bytes.NewReader(payload))
	if err != nil {
		return "", err
	}
	req.Header.Set("Content-Type", "application/json")
	if cfg.Provider == ProviderAnthropic {
		if cfg.APIKey != "" {
			req.Header.Set("x-api-key", cfg.APIKey)
		}
		req.Header.Set("anthropic-version", "2023-06-01")
	} else if cfg.APIKey != "" {
		req.Header.Set("Authorization", "Bearer "+cfg.APIKey)
	}

	resp, err := effectiveClient.Do(req)
	if err != nil {
		return "", fmt.Errorf("请求模型接口失败：%w", err)
	}
	defer resp.Body.Close()
	if resp.StatusCode >= 300 && resp.StatusCode < 400 {
		return "", fmt.Errorf("模型服务端点不允许重定向（HTTP %d）", resp.StatusCode)
	}
	rawResp, err := io.ReadAll(io.LimitReader(resp.Body, maxHTTPResponseBytes+1))
	if err != nil {
		return "", fmt.Errorf("读取模型响应失败：%w", err)
	}
	if len(rawResp) > maxHTTPResponseBytes {
		return "", errors.New("模型响应体积超过 512 KiB 安全上限")
	}
	if resp.StatusCode < 200 || resp.StatusCode >= 300 {
		return "", fmt.Errorf("模型服务返回异常状态码 HTTP %d", resp.StatusCode)
	}

	if cfg.Provider == ProviderAnthropic {
		var parsed struct {
			Content []struct {
				Type string `json:"type"`
				Text string `json:"text"`
			} `json:"content"`
		}
		if err := json.Unmarshal(rawResp, &parsed); err != nil {
			return "", fmt.Errorf("解析 Anthropic 响应失败：%w", err)
		}
		var parts []string
		for _, item := range parsed.Content {
			if item.Text != "" {
				parts = append(parts, item.Text)
			}
		}
		if len(parts) == 0 {
			return "", errors.New("Anthropic 响应中未包含文本内容")
		}
		return strings.Join(parts, "\n"), nil
	}

	var parsed struct {
		Choices []struct {
			Message struct {
				Content string `json:"content"`
			} `json:"message"`
		} `json:"choices"`
	}
	if err := json.Unmarshal(rawResp, &parsed); err != nil {
		return "", fmt.Errorf("解析模型响应失败：%w", err)
	}
	if len(parsed.Choices) == 0 || strings.TrimSpace(parsed.Choices[0].Message.Content) == "" {
		return "", errors.New("模型未返回有效候选内容")
	}
	return parsed.Choices[0].Message.Content, nil
}

// BuildWidgetAddPayload 构造直接发送到原生内核 widgetAdd IPC 的声明式组件载荷。
func BuildWidgetAddPayload(specJSON, size, material string, opacity float64) (map[string]any, *ParsedSpecSummary, error) {
	summary, issues := ValidateSpec(specJSON)
	if len(issues) > 0 {
		return nil, summary, errors.New(issues[0].MessageZh)
	}
	if size == "" {
		size = "medium"
	}
	if material == "" {
		material = "liquidGlass"
	}
	if opacity < 0.05 || opacity > 1.0 {
		opacity = 1.0
	}
	// 紧凑序列化后写入 config.declarativeSpec，减少 IPC 与配置文件体积
	var compact bytes.Buffer
	if err := json.Compact(&compact, []byte(specJSON)); err != nil {
		return nil, summary, err
	}
	payload := map[string]any{
		"kind":     "declarative",
		"size":     size,
		"style":    "original",
		"scale":    1.25,
		"material": material,
		"opacity":  opacity,
		"config": map[string]any{
			"declarativeSpec":  compact.String(),
			"declarativeId":    summary.ID,
			"declarativeTitle": summary.Name,
		},
	}
	return payload, summary, nil
}

// ExportDotIsleWidget 将声明式组件 JSON 封装为带 SHA-256 校验与沙箱审计的 .dotisle-widget 包。
func ExportDotIsleWidget(specJSON string) ([]byte, widgetdeck.WidgetPackage, error) {
	if _, issues := ValidateSpec(specJSON); len(issues) > 0 {
		return nil, widgetdeck.WidgetPackage{}, errors.New(issues[0].MessageZh)
	}
	var spec map[string]any
	if err := json.Unmarshal([]byte(specJSON), &spec); err != nil {
		return nil, widgetdeck.WidgetPackage{}, err
	}
	return widgetdeck.ExportWidgetPackage(spec)
}

// ImportDotIsleWidget 解析并校验 .dotisle-widget 文件，返回美化后的声明式 JSON 与审计报告。
func ImportDotIsleWidget(raw []byte) (string, widgetdeck.SandboxAudit, error) {
	pkg, audit, err := widgetdeck.ParseWidgetPackage(raw)
	if err != nil {
		return "", audit, err
	}
	pretty, err := json.MarshalIndent(pkg.Spec, "", "  ")
	if err != nil {
		return "", audit, err
	}
	if _, issues := ValidateSpec(string(pretty)); len(issues) > 0 {
		return "", audit, errors.New(issues[0].MessageZh)
	}
	return string(pretty), audit, nil
}

// StudioWorkspace 管理本地 Data/WidgetStudio 目录中的草稿与 BYOK 配置。
type StudioWorkspace struct {
	Dir string
}

// NewStudioWorkspace 创建本地工坊工作区句柄。
func NewStudioWorkspace(dataDir string) *StudioWorkspace {
	if strings.TrimSpace(dataDir) == "" {
		dataDir = "."
	}
	return &StudioWorkspace{Dir: filepath.Join(dataDir, "WidgetStudio")}
}

// storedProviderConfig 为 provider.json 落盘结构，严禁包含明文 apiKey 字段。
type storedProviderConfig struct {
	Provider    string `json:"provider"`
	BaseURL     string `json:"baseUrl"`
	APIKeyDPAPI string `json:"apiKeyDpapi,omitempty"`
	Model       string `json:"model"`
	TimeoutSec  int    `json:"timeoutSec,omitempty"`
}

// legacyStoredProviderConfig 仅用于反序列化兼容检测历史明文 apiKey 字段。
type legacyStoredProviderConfig struct {
	storedProviderConfig
	LegacyAPIKey string `json:"apiKey,omitempty"`
}

// LoadProviderWithError 读取本地 BYOK 配置并返回解密/安全校验错误；
// 损坏或跨机 DPAPI 密文不会伪造凭据，且不会清空原文件。
func (w *StudioWorkspace) LoadProviderWithError() (ProviderConfig, error) {
	cfg := DefaultProviderConfig()
	providerPath := filepath.Join(w.Dir, "provider.json")
	if err := checkSafeWorkspacePath(w.Dir, providerPath); err != nil {
		return cfg, err
	}
	raw, err := os.ReadFile(providerPath)
	if err != nil {
		if os.IsNotExist(err) {
			return cfg, nil
		}
		return cfg, err
	}
	var disk legacyStoredProviderConfig
	if err := json.Unmarshal(raw, &disk); err != nil {
		return DefaultProviderConfig(), fmt.Errorf("解析 provider.json 失败：%w", err)
	}
	cfg = ProviderConfig{
		Provider:   disk.Provider,
		BaseURL:    disk.BaseURL,
		Model:      disk.Model,
		TimeoutSec: disk.TimeoutSec,
	}.Normalize()

	if strings.TrimSpace(disk.APIKeyDPAPI) != "" {
		plain, decErr := unprotectAPIKey(strings.TrimSpace(disk.APIKeyDPAPI))
		if decErr != nil {
			return cfg, decErr
		}
		cfg.APIKey = strings.TrimSpace(plain)
		return cfg, nil
	}

	if legacy := strings.TrimSpace(disk.LegacyAPIKey); legacy != "" {
		if runtime.GOOS == "windows" {
			migrated := cfg
			migrated.APIKey = legacy
			if err := w.SaveProvider(migrated); err != nil {
				return cfg, fmt.Errorf("检测到历史明文 API Key，自动迁移为 DPAPI 加密失败：%w", err)
			}
			return migrated, nil
		}
		return cfg, errors.New("检测到历史明文 apiKey 字段，已拒绝加载；请重新配置并移除明文凭据")
	}

	return cfg, nil
}

// LoadProvider 读取本地 BYOK 配置；不存在或凭据解密失败时返回安全的非敏感配置（绝不伪造凭据）。
func (w *StudioWorkspace) LoadProvider() ProviderConfig {
	cfg, _ := w.LoadProviderWithError()
	return cfg
}

// SaveProvider 以受保护权限与加密凭据原子保存本地 BYOK 配置（严禁落盘明文 apiKey）。
func (w *StudioWorkspace) SaveProvider(cfg ProviderConfig) error {
	cfg = cfg.Normalize()
	if err := checkSafeWorkspacePath(w.Dir, ""); err != nil {
		return err
	}
	stored := storedProviderConfig{
		Provider:   cfg.Provider,
		BaseURL:    cfg.BaseURL,
		Model:      cfg.Model,
		TimeoutSec: cfg.TimeoutSec,
	}
	if cfg.APIKey != "" {
		sealed, err := protectAPIKey(cfg.APIKey)
		if err != nil {
			return err
		}
		stored.APIKeyDPAPI = sealed
	}
	if err := os.MkdirAll(w.Dir, 0o700); err != nil {
		return err
	}
	raw, err := json.MarshalIndent(stored, "", "  ")
	if err != nil {
		return err
	}
	return writeFileAtomic(filepath.Join(w.Dir, "provider.json"), raw, 0o600)
}

// LoadDrafts 读取工作区保存的全部自定义小组件草稿。
func (w *StudioWorkspace) LoadDrafts() []DraftRecord {
	draftsPath := filepath.Join(w.Dir, "drafts.json")
	if err := checkSafeWorkspacePath(w.Dir, draftsPath); err != nil {
		return nil
	}
	raw, err := os.ReadFile(draftsPath)
	if err != nil {
		return nil
	}
	var out []DraftRecord
	if err := json.Unmarshal(raw, &out); err != nil {
		return nil
	}
	return out
}

// SaveDraft 按 ID 新增或更新一条草稿并持久化。
func (w *StudioWorkspace) SaveDraft(rec DraftRecord) ([]DraftRecord, error) {
	if err := checkSafeWorkspacePath(w.Dir, ""); err != nil {
		return nil, err
	}
	if err := os.MkdirAll(w.Dir, 0o700); err != nil {
		return nil, err
	}
	rec.ID = strings.TrimSpace(rec.ID)
	if rec.ID == "" {
		rec.ID = fmt.Sprintf("draft-%d", time.Now().UnixMilli())
	}
	rec.Name = strings.TrimSpace(rec.Name)
	if rec.Name == "" {
		rec.Name = "未命名组件"
	}
	if rec.Size == "" {
		rec.Size = "medium"
	}
	rec.UpdatedAt = time.Now().UTC().Format(time.RFC3339)

	drafts := w.LoadDrafts()
	replaced := false
	for i := range drafts {
		if drafts[i].ID == rec.ID {
			drafts[i] = rec
			replaced = true
			break
		}
	}
	if !replaced {
		drafts = append([]DraftRecord{rec}, drafts...)
	}
	raw, err := json.MarshalIndent(drafts, "", "  ")
	if err != nil {
		return nil, err
	}
	if err := writeFileAtomic(filepath.Join(w.Dir, "drafts.json"), raw, 0o644); err != nil {
		return nil, err
	}
	return drafts, nil
}

// DeleteDraft 按 ID 删除一条草稿。
func (w *StudioWorkspace) DeleteDraft(id string) ([]DraftRecord, error) {
	if err := checkSafeWorkspacePath(w.Dir, ""); err != nil {
		return nil, err
	}
	drafts := w.LoadDrafts()
	kept := make([]DraftRecord, 0, len(drafts))
	for _, d := range drafts {
		if d.ID != id {
			kept = append(kept, d)
		}
	}
	if err := os.MkdirAll(w.Dir, 0o700); err != nil {
		return nil, err
	}
	raw, err := json.MarshalIndent(kept, "", "  ")
	if err != nil {
		return nil, err
	}
	if err := writeFileAtomic(filepath.Join(w.Dir, "drafts.json"), raw, 0o644); err != nil {
		return nil, err
	}
	return kept, nil
}

func asString(v any) string {
	s, _ := v.(string)
	return s
}

func asNumber(v any) (float64, bool) {
	switch n := v.(type) {
	case float64:
		return n, true
	case int:
		return float64(n), true
	case json.Number:
		f, err := n.Float64()
		return f, err == nil
	default:
		return 0, false
	}
}

func isSafeID(id string) bool {
	if len(id) < 2 || len(id) > 64 {
		return false
	}
	for _, r := range id {
		if (r >= 'a' && r <= 'z') || (r >= 'A' && r <= 'Z') || (r >= '0' && r <= '9') || r == '-' || r == '_' {
			continue
		}
		return false
	}
	return true
}

func firstNonEmpty(a, b string) string {
	if strings.TrimSpace(a) != "" {
		return a
	}
	return b
}
