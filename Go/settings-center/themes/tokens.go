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
	BorderControl     uint32 // 活跃控件边界（输入框/下拉框等），严格满足 WCAG 2.2 SC 1.4.11 >= 3.0:1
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

// 间距与布局常量（Quiet Desktop Craft 桌面级紧凑标尺），单位为 DIP。
const (
	Grid60       float32 = 4
	CardPad60    float32 = 18
	CardGap60    float32 = 14
	PageX60      float32 = 24
	PageTop60    float32 = 16
	PageBottom60 float32 = 24
	RowHeight44  float32 = 46
	RowHeight56  float32 = 54

	// 桌面端圆角阶梯：卡片 12dp，内嵌容器 10dp，按钮/分段控件 8dp，徽章标签 6dp。
	RadiusCard60    float32 = 12
	RadiusInset60   float32 = 10
	RadiusControl60 float32 = 8
	RadiusSegment60 float32 = 8
	RadiusTag60     float32 = 6

	MinFontSize60  float32 = 12
	CJKMaxWeight60 int     = 600
)

// BlendAlpha60 将携带透明度的前景色按标准 sRGB alpha 合成公式叠放到不透明背景色上。
func BlendAlpha60(fg AlphaColor60, bg uint32) uint32 {
	a := fg.Alpha
	if a <= 0 {
		return bg & 0xFFFFFF
	}
	if a >= 1 {
		return fg.RGB & 0xFFFFFF
	}
	blend := func(shift uint32) uint32 {
		f := float64((fg.RGB >> shift) & 0xFF)
		b := float64((bg >> shift) & 0xFF)
		v := uint32(f*a + b*(1-a) + 0.5)
		if v > 255 {
			v = 255
		}
		return v << shift
	}
	return blend(16) | blend(8) | blend(0)
}

// Tokens60 返回指定主题（浅色或暗色）对应的权威设计令牌集合（Quiet Desktop Craft），
// 校准全部文本对 >= 4.5:1（WCAG 2.2 SC 1.4.3）及活跃控件边界/开关轨道/焦点指示器 >= 3.0:1
// （WCAG 2.2 SC 1.4.11），同时将纯装饰性容器描边与行间分割线保持在柔和的 6%~8% 发丝质感。
func Tokens60(dark bool) Palette60 {
	if dark {
		return Palette60{
			Dark:              true,
			BgSidebar:         0x141518,
			BgCanvas:          0x181A1E,
			BgSurface:         0x202329,
			BorderSurface:     AlphaColor60{RGB: 0xFFFFFF, Alpha: 0.08},
			BorderControl:     0x7D8594,
			ShadowSurface:     AlphaColor60{RGB: 0x000000, Alpha: 0},
			HasSurfaceShadow:  false,
			BgInset:           0x282C34,
			BgControl:         0x303540,
			BgControlSelected: 0x434956,
			ShadowSelected:    AlphaColor60{RGB: 0x000000, Alpha: 0},
			HasSelectedShadow: false,
			BgRowHover:        AlphaColor60{RGB: 0xFFFFFF, Alpha: 0.06},
			BgRowActive:       AlphaColor60{RGB: 0x5B9BFF, Alpha: 0.16},
			Divider:           AlphaColor60{RGB: 0xFFFFFF, Alpha: 0.07},
			SwitchTrackOff:    0x7D8594,
			TextPrimary:       0xF3F4F6,
			TextSecondary:     0xB4BCC8,
			TextTertiary:      0xABB3C0,
			Accent:            0x5B9BFF,
			AccentTextOn:      0x0A1018,
			SemFocus:          0xA59BFF,
			SemWater:          0x52C4FF,
			SemHealth:         0x4CD964,
			SemWarning:        0xFFA149,
			SemCritical:       0xFF7A70,
			SemMusic:          0xF5C242,
		}
	}
	return Palette60{
		Dark:              false,
		BgSidebar:         0xF3F4F6,
		BgCanvas:          0xF8F9FA,
		BgSurface:         0xFFFFFF,
		BorderSurface:     AlphaColor60{RGB: 0x000000, Alpha: 0.07},
		BorderControl:     0x838B97,
		ShadowSurface:     AlphaColor60{RGB: 0x000000, Alpha: 0.03},
		HasSurfaceShadow:  true,
		BgInset:           0xEFF1F4,
		BgControl:         0xE5E7EB,
		BgControlSelected: 0xFFFFFF,
		ShadowSelected:    AlphaColor60{RGB: 0x000000, Alpha: 0.08},
		HasSelectedShadow: true,
		BgRowHover:        AlphaColor60{RGB: 0x000000, Alpha: 0.045},
		BgRowActive:       AlphaColor60{RGB: 0x2563EB, Alpha: 0.10},
		Divider:           AlphaColor60{RGB: 0x000000, Alpha: 0.06},
		SwitchTrackOff:    0x737B87,
		TextPrimary:       0x111827,
		TextSecondary:     0x4B5563,
		TextTertiary:      0x555D6B,
		Accent:            0x1D5BD6,
		AccentTextOn:      0xFFFFFF,
		SemFocus:          0x4E3CE8,
		SemWater:          0x00669E,
		SemHealth:         0x0B7A20,
		SemWarning:        0xA64B00,
		SemCritical:       0xC4231B,
		SemMusic:          0x8F5E00,
	}
}

// HighContrastTokens60 返回不透明高对比度调色板（文本 >= 7.0:1，边框/控件 >= 4.5:1，关闭半透明阴影）。
func HighContrastTokens60(dark bool) Palette60 {
	if dark {
		return Palette60{
			Dark:              true,
			BgSidebar:         0x000000,
			BgCanvas:          0x000000,
			BgSurface:         0x000000,
			BorderSurface:     AlphaColor60{RGB: 0xFFFFFF, Alpha: 1.0},
			BorderControl:     0xFFFFFF,
			ShadowSurface:     AlphaColor60{RGB: 0x000000, Alpha: 0},
			HasSurfaceShadow:  false,
			BgInset:           0x121212,
			BgControl:         0x1A1A1A,
			BgControlSelected: 0x2A2A2A,
			ShadowSelected:    AlphaColor60{RGB: 0x000000, Alpha: 0},
			HasSelectedShadow: false,
			BgRowHover:        AlphaColor60{RGB: 0x1F1F1F, Alpha: 1.0},
			BgRowActive:       AlphaColor60{RGB: 0x002B5C, Alpha: 1.0},
			Divider:           AlphaColor60{RGB: 0xFFFFFF, Alpha: 1.0},
			SwitchTrackOff:    0xA6A6A6,
			TextPrimary:       0xFFFFFF,
			TextSecondary:     0xE6E6E6,
			TextTertiary:      0xCCCCCC,
			Accent:            0x7CC4FF,
			AccentTextOn:      0x000000,
			SemFocus:          0xBEB8FF,
			SemWater:          0x7AD4FF,
			SemHealth:         0x6EEB83,
			SemWarning:        0xFFC078,
			SemCritical:       0xFF9992,
			SemMusic:          0xFFD966,
		}
	}
	return Palette60{
		Dark:              false,
		BgSidebar:         0xFFFFFF,
		BgCanvas:          0xFFFFFF,
		BgSurface:         0xFFFFFF,
		BorderSurface:     AlphaColor60{RGB: 0x000000, Alpha: 1.0},
		BorderControl:     0x000000,
		ShadowSurface:     AlphaColor60{RGB: 0x000000, Alpha: 0},
		HasSurfaceShadow:  false,
		BgInset:           0xF5F5F5,
		BgControl:         0xEEEEEE,
		BgControlSelected: 0xFFFFFF,
		ShadowSelected:    AlphaColor60{RGB: 0x000000, Alpha: 0},
		HasSelectedShadow: false,
		BgRowHover:        AlphaColor60{RGB: 0xE6E6E6, Alpha: 1.0},
		BgRowActive:       AlphaColor60{RGB: 0xDCEBFF, Alpha: 1.0},
		Divider:           AlphaColor60{RGB: 0x000000, Alpha: 1.0},
		SwitchTrackOff:    0x595959,
		TextPrimary:       0x000000,
		TextSecondary:     0x262626,
		TextTertiary:      0x3B3B3B,
		Accent:            0x003D99,
		AccentTextOn:      0xFFFFFF,
		SemFocus:          0x2B1BB8,
		SemWater:          0x004A7A,
		SemHealth:         0x005212,
		SemWarning:        0x7A3200,
		SemCritical:       0x990000,
		SemMusic:          0x6B4400,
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

// 间距阶梯（严格 4pt 网格）与标准控件高度阶梯（DIP）。
const (
	SpaceXS60 float32 = 4
	SpaceSM60 float32 = 8
	SpaceMD60 float32 = 12
	SpaceLG60 float32 = 16
	SpaceXL60 float32 = 24

	ControlHSM60 float32 = 30
	ControlHMD60 float32 = 36
	ControlHLG60 float32 = 40
)

// TypeStyle60 定义受控字阶令牌（所有字号 >= MinFontSize60，字重 <= CJKMaxWeight60）。
type TypeStyle60 struct {
	Size       float32
	Weight     int
	LineHeight float32
}

var (
	TypePageTitle60    = TypeStyle60{Size: 20, Weight: 600, LineHeight: 28}
	TypeSectionTitle60 = TypeStyle60{Size: 15, Weight: 600, LineHeight: 21}
	TypeBody60         = TypeStyle60{Size: 13.5, Weight: 400, LineHeight: 19}
	TypeBodyStrong60   = TypeStyle60{Size: 13.5, Weight: 500, LineHeight: 19}
	TypeCaption60      = TypeStyle60{Size: 12, Weight: 400, LineHeight: 17}
	TypeBadge60        = TypeStyle60{Size: 12, Weight: 500, LineHeight: 16}
)

// MotionSpec60 定义交互动效时长令牌（毫秒）；减少动态效果模式下所有非必要过渡归零。
type MotionSpec60 struct {
	HoverMs int
	PressMs int
	ModalMs int
}

// MotionTokens60 返回当前动态效果偏好对应的交互动效时长令牌。
func MotionTokens60(reducedMotion bool) MotionSpec60 {
	if reducedMotion {
		return MotionSpec60{HoverMs: 0, PressMs: 0, ModalMs: 0}
	}
	return MotionSpec60{HoverMs: 120, PressMs: 80, ModalMs: 180}
}

// StatusTone60 标识组件级语义状态色调（用于徽章、状态横幅、提示条）。
type StatusTone60 int

const (
	ToneNeutral StatusTone60 = iota
	ToneAccent
	ToneSuccess
	ToneWarning
	ToneCritical
)

// ToneColors60 为某个 StatusTone60 派生出的前景色、已合成背景色与边框色。
type ToneColors60 struct {
	Foreground uint32
	Background uint32
	Border     uint32
}

// StatusTone 将语义状态映射到当前调色板（兼容浅色/暗色/高对比度），确保前景在背景上满足 WCAG 对比度。
func (p Palette60) StatusTone(tone StatusTone60) ToneColors60 {
	highContrast := !p.HasSurfaceShadow && p.BorderSurface.Alpha >= 0.99
	if tone == ToneNeutral {
		bg := p.BgInset
		border := BlendAlpha60(p.BorderSurface, p.BgSurface)
		if highContrast {
			border = p.BorderControl
		}
		return ToneColors60{
			Foreground: p.TextSecondary,
			Background: bg,
			Border:     border,
		}
	}

	var fg uint32
	switch tone {
	case ToneAccent:
		fg = p.Accent
	case ToneSuccess:
		fg = p.SemHealth
	case ToneWarning:
		fg = p.SemWarning
	case ToneCritical:
		fg = p.SemCritical
	default:
		fg = p.TextSecondary
	}

	if highContrast {
		return ToneColors60{
			Foreground: fg,
			Background: p.BgSurface,
			Border:     fg,
		}
	}

	bgAlpha := 0.10
	if p.Dark {
		bgAlpha = 0.13
	}
	bg := BlendAlpha60(AlphaColor60{RGB: fg, Alpha: bgAlpha}, p.BgSurface)
	border := BlendAlpha60(AlphaColor60{RGB: fg, Alpha: 0.28}, p.BgSurface)
	return ToneColors60{
		Foreground: fg,
		Background: bg,
		Border:     border,
	}
}

