// Package themes 中的 tokens.go 为点屿 1.0 控制中心提供集中设计令牌，
// 严格对齐视觉定稿 v1.1（§2.1-§2.5）：5 层暗色明度阶梯、6 个全端统一语义色、
// 4pt 间距网格、圆角与字阶约束。页面与组件只消费此处令牌，禁止散落硬编码色值。
package themes

import (
	_ "embed"
	"encoding/json"
	"fmt"
	"strconv"
	"strings"
)

//go:embed tokens60.json
var tokens60JSON []byte

type alphaColorJSON struct {
	RGB   string  `json:"rgb"`
	Alpha float64 `json:"alpha"`
}

type palette60JSON struct {
	BgSidebar         string         `json:"bgSidebar"`
	BgCanvas          string         `json:"bgCanvas"`
	BgSurface         string         `json:"bgSurface"`
	BorderSurface     alphaColorJSON `json:"borderSurface"`
	ShadowSurface     alphaColorJSON `json:"shadowSurface"`
	HasSurfaceShadow  bool           `json:"hasSurfaceShadow"`
	BgInset           string         `json:"bgInset"`
	BgControl         string         `json:"bgControl"`
	BgControlSelected string         `json:"bgControlSelected"`
	ShadowSelected    alphaColorJSON `json:"shadowSelected"`
	HasSelectedShadow bool           `json:"hasSelectedShadow"`
	BgRowHover        alphaColorJSON `json:"bgRowHover"`
	BgRowActive       alphaColorJSON `json:"bgRowActive"`
	Divider           alphaColorJSON `json:"divider"`
	SwitchTrackOff    string         `json:"switchTrackOff"`
	TextPrimary       string         `json:"textPrimary"`
	TextSecondary     string         `json:"textSecondary"`
	TextTertiary      string         `json:"textTertiary"`
	Accent            string         `json:"accent"`
	AccentTextOn      string         `json:"accentTextOn"`
	SemFocus          string         `json:"semFocus"`
	SemWater          string         `json:"semWater"`
	SemHealth         string         `json:"semHealth"`
	SemWarning        string         `json:"semWarning"`
	SemCritical       string         `json:"semCritical"`
	SemMusic          string         `json:"semMusic"`
}

type tokens60SpecJSON struct {
	MinFontSize60  float32 `json:"minFontSize60"`
	CJKMaxWeight60 int     `json:"cjkMaxWeight60"`
	Fonts          struct {
		UIStack []string `json:"uiStack"`
	} `json:"fonts"`
	Light palette60JSON `json:"light"`
	Dark  palette60JSON `json:"dark"`
}

var (
	lightTokens60 Palette60
	darkTokens60  Palette60
	uiFontStack60 []string
)

func mustHexRGB(raw string) uint32 {
	s := strings.TrimPrefix(strings.TrimSpace(raw), "#")
	v, err := strconv.ParseUint(s, 16, 32)
	if err != nil || len(s) != 6 {
		panic(fmt.Sprintf("invalid tokens60 hex color %q", raw))
	}
	return uint32(v)
}

func decodePalette60(dark bool, src palette60JSON) Palette60 {
	return Palette60{
		Dark:              dark,
		BgSidebar:         mustHexRGB(src.BgSidebar),
		BgCanvas:          mustHexRGB(src.BgCanvas),
		BgSurface:         mustHexRGB(src.BgSurface),
		BorderSurface:     AlphaColor60{RGB: mustHexRGB(src.BorderSurface.RGB), Alpha: src.BorderSurface.Alpha},
		ShadowSurface:     AlphaColor60{RGB: mustHexRGB(src.ShadowSurface.RGB), Alpha: src.ShadowSurface.Alpha},
		HasSurfaceShadow:  src.HasSurfaceShadow,
		BgInset:           mustHexRGB(src.BgInset),
		BgControl:         mustHexRGB(src.BgControl),
		BgControlSelected: mustHexRGB(src.BgControlSelected),
		ShadowSelected:    AlphaColor60{RGB: mustHexRGB(src.ShadowSelected.RGB), Alpha: src.ShadowSelected.Alpha},
		HasSelectedShadow: src.HasSelectedShadow,
		BgRowHover:        AlphaColor60{RGB: mustHexRGB(src.BgRowHover.RGB), Alpha: src.BgRowHover.Alpha},
		BgRowActive:       AlphaColor60{RGB: mustHexRGB(src.BgRowActive.RGB), Alpha: src.BgRowActive.Alpha},
		Divider:           AlphaColor60{RGB: mustHexRGB(src.Divider.RGB), Alpha: src.Divider.Alpha},
		SwitchTrackOff:    mustHexRGB(src.SwitchTrackOff),
		TextPrimary:       mustHexRGB(src.TextPrimary),
		TextSecondary:     mustHexRGB(src.TextSecondary),
		TextTertiary:      mustHexRGB(src.TextTertiary),
		Accent:            mustHexRGB(src.Accent),
		AccentTextOn:      mustHexRGB(src.AccentTextOn),
		SemFocus:          mustHexRGB(src.SemFocus),
		SemWater:          mustHexRGB(src.SemWater),
		SemHealth:         mustHexRGB(src.SemHealth),
		SemWarning:        mustHexRGB(src.SemWarning),
		SemCritical:       mustHexRGB(src.SemCritical),
		SemMusic:          mustHexRGB(src.SemMusic),
	}
}

func init() {
	var spec tokens60SpecJSON
	if err := json.Unmarshal(tokens60JSON, &spec); err != nil {
		panic(fmt.Sprintf("decode tokens60.json: %v", err))
	}
	lightTokens60 = decodePalette60(false, spec.Light)
	darkTokens60 = decodePalette60(true, spec.Dark)
	uiFontStack60 = append([]string(nil), spec.Fonts.UIStack...)
}

// UIFontStack60 returns a copy of the shared UI font fallback list from tokens60.json.
func UIFontStack60() []string {
	return append([]string(nil), uiFontStack60...)
}

// AlphaColor60 表示携带透明度的 RGB 色彩令牌。
type AlphaColor60 struct {
	RGB   uint32
	Alpha float64
}

// Palette60 定义控制中心 B-E 与公共外壳使用的全部颜色令牌。
type Palette60 struct {
	Dark bool

	// 中性背景与表面分层（暗色依靠 5 级明度区分层次，浅色叠加极轻投影）
	BgSidebar         uint32
	BgCanvas          uint32
	BgSurface         uint32
	BorderSurface     AlphaColor60
	ShadowSurface     AlphaColor60
	HasSurfaceShadow  bool
	BgInset           uint32
	BgControl         uint32
	BgControlSelected uint32
	ShadowSelected    AlphaColor60
	HasSelectedShadow bool
	BgRowHover        AlphaColor60
	BgRowActive       AlphaColor60
	Divider           AlphaColor60
	SwitchTrackOff    uint32

	// 文字与交互主色
	TextPrimary   uint32
	TextSecondary uint32
	TextTertiary  uint32
	Accent        uint32
	AccentTextOn  uint32

	// 6 个全端共享语义色（禁止页面自行另起语义色）
	SemFocus    uint32 // 靛蓝：番茄钟弧、专注柱、卫星岛环、"计时中"
	SemWater    uint32 // 喝水
	SemHealth   uint32 // 久坐活动、电量 > 20%、"已同步"状态点、活跃时长
	SemWarning  uint32 // 额度和余额偏低、2 小时内到期
	SemCritical uint32 // 凭证失效、逾期、错误
	SemMusic    uint32 // 歌词高亮、音浪
}

// 间距与布局常量（§2.3 与 §6.0），单位为 DIP。
const (
	Grid60       float32 = 4
	CardPad60    float32 = 20
	CardGap60    float32 = 16
	PageX60      float32 = 28
	PageTop60    float32 = 20
	PageBottom60 float32 = 24
	RowHeight44  float32 = 44
	RowHeight56  float32 = 56

	RadiusCard60    float32 = 16
	RadiusControl60 float32 = 10
	RadiusSegment60 float32 = 8
	RadiusTag60     float32 = 6

	MinFontSize60  float32 = 12
	CJKMaxWeight60 int     = 600
)

// Tokens60 返回指定主题（浅色或暗色）对应的权威设计令牌集合（来自嵌入的 tokens60.json）。
func Tokens60(dark bool) Palette60 {
	if dark {
		return darkTokens60
	}
	return lightTokens60
}

// SemIconBgAlpha 返回语义色图标容器背景不透明度（浅色 16%，暗色 20%）。
func (p Palette60) SemIconBgAlpha() float64 {
	if p.Dark {
		return 0.20
	}
	return 0.16
}

// SemTagBgAlpha 返回语义色标签背景不透明度（浅色 12%，暗色 18%）。
func (p Palette60) SemTagBgAlpha() float64 {
	if p.Dark {
		return 0.18
	}
	return 0.12
}
