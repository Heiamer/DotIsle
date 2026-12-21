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

// 间距与布局常量（严格对齐 ColorOS 17 / COUI 17 设计规范），单位为 DIP。
const (
	Grid60       float32 = 4
	CardPad60    float32 = 20
	CardGap60    float32 = 16
	PageX60      float32 = 24
	PageTop60    float32 = 16
	PageBottom60 float32 = 24
	RowHeight44  float32 = 48
	RowHeight56  float32 = 58

	// COUI 17 COUIRoundCorner 圆角阶梯：卡片 XXL=24dp，内嵌容器 L=16dp，
	// 控件/导航项 M=12dp（按钮与分段控件在渲染层自动使用全胶囊 h/2），标签 S=8dp。
	RadiusCard60    float32 = 24
	RadiusInset60   float32 = 16
	RadiusControl60 float32 = 12
	RadiusSegment60 float32 = 12
	RadiusTag60     float32 = 8

	MinFontSize60  float32 = 12
	CJKMaxWeight60 int     = 600
)

// Tokens60 返回指定主题（浅色或暗色）对应的权威 COUI 17 设计令牌集合，
// 色值严格对齐 ItosEO/COUI-Kit 的 CouiPresets / CouiColor / CouiSwitchDefaults / CouiButtonDefaults。
func Tokens60(dark bool) Palette60 {
	if dark {
		return Palette60{
			Dark:              true,
			BgSidebar:         0x1E1E1E, // COUI-Kit Dark.surface #1E1E1E
			BgCanvas:          0x000000, // COUI-Kit Dark.background #000000
			BgSurface:         0x1A1A1A, // COUI-Kit Dark.card (#1AFFFFFF over #000000)
			BorderSurface:     AlphaColor60{RGB: 0xFFFFFF, Alpha: 0.06},
			ShadowSurface:     AlphaColor60{RGB: 0x000000, Alpha: 0},
			HasSurfaceShadow:  false,
			BgInset:           0x262626, // COUI-Kit 内嵌容器
			BgControl:         0x333333, // COUI-Kit Dark.container #333333
			BgControlSelected: 0x454545, // COUI-Kit indicatorColor (#33FFFFFF over card)
			ShadowSelected:    AlphaColor60{RGB: 0x000000, Alpha: 0},
			HasSelectedShadow: false,
			BgRowHover:        AlphaColor60{RGB: 0xFFFFFF, Alpha: 0.08},
			BgRowActive:       AlphaColor60{RGB: 0x1A8CFF, Alpha: 0.22},
			Divider:           AlphaColor60{RGB: 0xFFFFFF, Alpha: 0.16}, // COUI-Kit Dark.outlineVariant
			SwitchTrackOff:    0x404040,                                 // COUI-Kit Switch uncheckedTrack (#40FFFFFF)
			TextPrimary:       0xE6E6E6,                                 // COUI-Kit Dark.onSurface #E6FFFFFF
			TextSecondary:     0x8A8A8A,                                 // COUI-Kit Dark.onSurfaceVariant #8AFFFFFF
			TextTertiary:      0x595959,                                 // COUI-Kit disabled
			Accent:            0x1A8CFF,                                 // COUI-Kit Night.BLUE #1A8CFF
			AccentTextOn:      0xFFFFFF,                                 // COUI-Kit onAccent
			SemFocus:          0x7161FF,                                 // 专注紫
			SemWater:          0x00A1FF,                                 // COUI-Kit CYAN_BLUE #00A1FF
			SemHealth:         0x24B232,                                 // COUI-Kit Night.GREEN #24B232
			SemWarning:        0xF08222,                                 // COUI-Kit Night.ORANGE #F08222
			SemCritical:       0xEB493D,                                 // COUI-Kit Night.RED #EB493D
			SemMusic:          0xE5A100,                                 // COUI-Kit Night.YELLOW #E5A100
		}
	}
	return Palette60{
		Dark:              false,
		BgSidebar:         0xFAFAFA, // COUI-Kit 浅色侧栏
		BgCanvas:          0xF0F1F2, // COUI-Kit Light.background #F0F1F2
		BgSurface:         0xFFFFFF, // COUI-Kit Light.card #FFFFFF
		BorderSurface:     AlphaColor60{RGB: 0x000000, Alpha: 0.04},
		ShadowSurface:     AlphaColor60{RGB: 0x000000, Alpha: 0.03},
		HasSurfaceShadow:  true,
		BgInset:           0xF2F3F5, // COUI-Kit 内嵌软槽
		BgControl:         0xEBEBEB, // COUI-Kit secondaryColors (#14000000 over #FFFFFF)
		BgControlSelected: 0xFFFFFF, // COUI-Kit indicatorColor
		ShadowSelected:    AlphaColor60{RGB: 0x000000, Alpha: 0.08},
		HasSelectedShadow: true,
		BgRowHover:        AlphaColor60{RGB: 0x000000, Alpha: 0.05},
		BgRowActive:       AlphaColor60{RGB: 0x0080FF, Alpha: 0.12},
		Divider:           AlphaColor60{RGB: 0x000000, Alpha: 0.12}, // COUI-Kit Light.outlineVariant #1F000000
		SwitchTrackOff:    0xD6D6D6,                                 // COUI-Kit Switch uncheckedTrack (#29000000)
		TextPrimary:       0x191919,                                 // COUI-Kit Light.onSurface #E6000000
		TextSecondary:     0x757575,                                 // COUI-Kit Light.onSurfaceVariant #8A000000
		TextTertiary:      0xA8A8A8,                                 // COUI-Kit disabled
		Accent:            0x0080FF,                                 // COUI-Kit Day.BLUE #0080FF
		AccentTextOn:      0xFFFFFF,                                 // COUI-Kit onAccent
		SemFocus:          0x5A47FF,                                 // 专注紫
		SemWater:          0x00A1FF,                                 // COUI-Kit Day.CYAN_BLUE #00A1FF
		SemHealth:         0x00BD13,                                 // COUI-Kit Day.GREEN #00BD13
		SemWarning:        0xFF7700,                                 // COUI-Kit Day.ORANGE #FF7700
		SemCritical:       0xEB3B2F,                                 // COUI-Kit Day.RED #EB3B2F
		SemMusic:          0xFFB200,                                 // COUI-Kit Day.YELLOW #FFB200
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
