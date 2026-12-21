// Package themes 中的 tokens.go 为点屿 1.0 控制中心提供集中设计令牌，
// 严格对齐视觉定稿 v1.1（§2.1-§2.5）：5 层暗色明度阶梯、6 个全端统一语义色、
// 4pt 间距网格、圆角与字阶约束。页面与组件只消费此处令牌，禁止散落硬编码色值。
package themes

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

// Tokens60 返回指定主题（浅色或暗色）对应的权威设计令牌集合，
// 满足 WCAG 2.2 AA 对比度要求（SC 1.4.3 文本 ≥ 4.5:1，SC 1.4.11 控件边界/焦点环 ≥ 3.0:1）。
func Tokens60(dark bool) Palette60 {
	if dark {
		return Palette60{
			Dark:              true,
			BgSidebar:         0x121316,
			BgCanvas:          0x0E0F11,
			BgSurface:         0x1A1B1F,
			BorderSurface:     AlphaColor60{RGB: 0xFFFFFF, Alpha: 0.42},
			ShadowSurface:     AlphaColor60{RGB: 0x000000, Alpha: 0},
			HasSurfaceShadow:  false,
			BgInset:           0x232429,
			BgControl:         0x2A2B31,
			BgControlSelected: 0x353740,
			ShadowSelected:    AlphaColor60{RGB: 0x000000, Alpha: 0},
			HasSelectedShadow: false,
			BgRowHover:        AlphaColor60{RGB: 0xFFFFFF, Alpha: 0.06},
			BgRowActive:       AlphaColor60{RGB: 0x58ACFF, Alpha: 0.14},
			Divider:           AlphaColor60{RGB: 0xFFFFFF, Alpha: 0.16},
			SwitchTrackOff:    0x787B87,
			TextPrimary:       0xF2F3F5,
			TextSecondary:     0xB8BCC6,
			TextTertiary:      0xA4A8B4,
			Accent:            0x58ACFF,
			AccentTextOn:      0x0B1524,
			SemFocus:          0x9695FF,
			SemWater:          0x64D2FF,
			SemHealth:         0x3AD964,
			SemWarning:        0xFFAC26,
			SemCritical:       0xFF7069,
			SemMusic:          0xFFE0A8,
		}
	}
	return Palette60{
		Dark:              false,
		BgSidebar:         0xECEEF2,
		BgCanvas:          0xF5F6F8,
		BgSurface:         0xFFFFFF,
		BorderSurface:     AlphaColor60{RGB: 0x0F172A, Alpha: 0.50},
		ShadowSurface:     AlphaColor60{RGB: 0x0F172A, Alpha: 0.04},
		HasSurfaceShadow:  true,
		BgInset:           0xF3F4F7,
		BgControl:         0xEBEDF2,
		BgControlSelected: 0xFFFFFF,
		ShadowSelected:    AlphaColor60{RGB: 0x000000, Alpha: 0.08},
		HasSelectedShadow: true,
		BgRowHover:        AlphaColor60{RGB: 0x0F172A, Alpha: 0.05},
		BgRowActive:       AlphaColor60{RGB: 0x0066CC, Alpha: 0.08},
		Divider:           AlphaColor60{RGB: 0x0F172A, Alpha: 0.16},
		SwitchTrackOff:    0x767B86,
		TextPrimary:       0x14171F,
		TextSecondary:     0x4B505C,
		TextTertiary:      0x595E6B,
		Accent:            0x0066CC,
		AccentTextOn:      0xFFFFFF,
		SemFocus:          0x4644C4,
		SemWater:          0x00608C,
		SemHealth:         0x0F6E2E,
		SemWarning:        0x964900,
		SemCritical:       0xB8181E,
		SemMusic:          0x7D5000,
	}
}

// HighContrastTokens60 返回不透明的高对比度设计令牌集合（文本 ≥ 7.0:1，边框/轨道/焦点环 ≥ 4.5:1，禁用半透明阴影）。
func HighContrastTokens60(dark bool) Palette60 {
	if dark {
		return Palette60{
			Dark:              true,
			BgSidebar:         0x000000,
			BgCanvas:          0x000000,
			BgSurface:         0x0A0A0A,
			BorderSurface:     AlphaColor60{RGB: 0xF0F0F0, Alpha: 1.0},
			ShadowSurface:     AlphaColor60{RGB: 0x000000, Alpha: 0},
			HasSurfaceShadow:  false,
			BgInset:           0x141414,
			BgControl:         0x1C1C1C,
			BgControlSelected: 0x2B2B2B,
			ShadowSelected:    AlphaColor60{RGB: 0x000000, Alpha: 0},
			HasSelectedShadow: false,
			BgRowHover:        AlphaColor60{RGB: 0x262626, Alpha: 1.0},
			BgRowActive:       AlphaColor60{RGB: 0x0F2B4D, Alpha: 1.0},
			Divider:           AlphaColor60{RGB: 0xF0F0F0, Alpha: 1.0},
			SwitchTrackOff:    0x8A8A8A,
			TextPrimary:       0xFFFFFF,
			TextSecondary:     0xE6E6E6,
			TextTertiary:      0xD4D4D4,
			Accent:            0x7CC4FF,
			AccentTextOn:      0x000000,
			SemFocus:          0xC0BFFF,
			SemWater:          0x8CE0FF,
			SemHealth:         0x6BFF91,
			SemWarning:        0xFFD166,
			SemCritical:       0xFF9E99,
			SemMusic:          0xFFE8B8,
		}
	}
	return Palette60{
		Dark:              false,
		BgSidebar:         0xF2F2F2,
		BgCanvas:          0xFFFFFF,
		BgSurface:         0xFFFFFF,
		BorderSurface:     AlphaColor60{RGB: 0x111111, Alpha: 1.0},
		ShadowSurface:     AlphaColor60{RGB: 0x000000, Alpha: 0},
		HasSurfaceShadow:  false,
		BgInset:           0xF2F2F2,
		BgControl:         0xE8E8E8,
		BgControlSelected: 0xFFFFFF,
		ShadowSelected:    AlphaColor60{RGB: 0x000000, Alpha: 0},
		HasSelectedShadow: false,
		BgRowHover:        AlphaColor60{RGB: 0xE0E0E0, Alpha: 1.0},
		BgRowActive:       AlphaColor60{RGB: 0xD9E8FF, Alpha: 1.0},
		Divider:           AlphaColor60{RGB: 0x111111, Alpha: 1.0},
		SwitchTrackOff:    0x525252,
		TextPrimary:       0x000000,
		TextSecondary:     0x1F1F1F,
		TextTertiary:      0x2E2E2E,
		Accent:            0x004494,
		AccentTextOn:      0xFFFFFF,
		SemFocus:          0x2D239E,
		SemWater:          0x004266,
		SemHealth:         0x064D1C,
		SemWarning:        0x6B3200,
		SemCritical:       0x82080E,
		SemMusic:          0x593700,
	}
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
