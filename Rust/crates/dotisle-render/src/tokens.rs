//! 点屿 DotIsle 1.0 视觉定稿 v1.1 共享设计令牌（§2.1-§2.5、§5.1-§5.4）。
//!
//! 为 Rust 侧的灵动岛、A1 音乐展开卡、A2 顶部通知、A3 任务栏微条与 A4 桌面组件
//! 提供统一的浅/暗色中性阶梯、6 个语义色、圆角与字体约束，避免页面与组件自行散落色值。

/// 带 Alpha 的 `0xAARRGGBB` 色彩打包辅助函数。
pub const fn argb(rgb: u32, alpha: f64) -> u32 {
    let a = ((alpha * 255.0 + 0.5) as u32) & 0xFF;
    (a << 24) | (rgb & 0x00FF_FFFF)
}

/// 全局最小字号（§2.2）：全界面不得出现小于 `12.0 DIP` 的可读文本。
pub const MIN_FONT_SIZE: f32 = 12.0;

/// 中文与通用界面文本最大字重（§2.2）：严禁使用 `700`。
pub const CJK_MAX_WEIGHT: u16 = 600;

/// 字体族默认值（§2.2）：Windows 优先系统 `Segoe UI Variable`，中文由 `Noto Sans SC` 兜底。
pub const DEFAULT_LATIN_FAMILY: &str = "Segoe UI Variable";
pub const DEFAULT_CJK_FAMILY: &str = "Noto Sans SC";
pub const DEFAULT_MONO_DIGITS_FAMILY: &str = "Space Mono";

/// 间距与圆角令牌（§2.3）。
pub const RADIUS_CARD: f64 = 16.0;
pub const RADIUS_CONTROL: f64 = 10.0;
pub const RADIUS_TAG: f64 = 6.0;

/// A2 统一弹窗卡片尺寸与三线对齐令牌（§5.1）。
pub const A2_WIDTH: f64 = 440.0;
pub const A2_HEIGHT_COMPACT: f64 = 64.0;
pub const A2_HEIGHT_STANDARD: f64 = 80.0;
pub const A2_HEIGHT_EXPANDED: f64 = 124.0;
pub const A2_RADIUS_MAX: f64 = 24.0;
pub const A2_PAD: f64 = 16.0;
pub const A2_ICON_SIZE: f64 = 40.0;
pub const A2_ICON_RADIUS: f64 = 12.0;
pub const A2_ICON_GLYPH_SIZE: f64 = 20.0;
pub const A2_TITLE_OFFSET_X: f64 = 68.0; // x+16 图标起点 + 40 图标宽 + 12 间距
pub const A2_BUTTON_HEIGHT: f64 = 32.0;
pub const A2_BUTTON_PAD_X: f64 = 14.0;

/// A3 任务栏微条材质与尺寸令牌（§5.2）。
pub const A3_LIGHT_PILL_BG: u32 = 0xEB_F2_F6_FA; // #F2F6FA @ 92%
pub const A3_LIGHT_PILL_BORDER: u32 = 0x14_0F_17_2A; // rgba(15,23,42,0.08)
pub const A3_LIGHT_MUSIC_TEXT: u32 = 0xFF_0B_6B_CB; // 浅色任务栏音乐高亮色

/// 控制中心 / 桌面组件共用浅色与暗色完整调色盘（`0xAARRGGBB`）。
#[derive(Clone, Copy, Debug)]
pub struct ThemeTokens {
    pub dark: bool,
    pub bg_sidebar: u32,
    pub bg_canvas: u32,
    pub bg_surface: u32,
    pub border_surface: u32,
    pub bg_inset: u32,
    pub bg_control: u32,
    pub bg_control_selected: u32,
    pub bg_row_hover: u32,
    pub bg_row_active: u32,
    pub divider: u32,
    pub switch_off: u32,

    pub text_primary: u32,
    pub text_secondary: u32,
    pub text_tertiary: u32,
    pub accent: u32,
    pub accent_text_on: u32,

    pub sem_focus: u32,
    pub sem_water: u32,
    pub sem_health: u32,
    pub sem_warning: u32,
    pub sem_critical: u32,
    pub sem_music: u32,
}

impl ThemeTokens {
    /// 返回浅色或暗色主题令牌。
    pub const fn for_theme(dark: bool) -> Self {
        if dark {
            Self::DARK
        } else {
            Self::LIGHT
        }
    }

    /// 浅色主题权威令牌（§2.1）。
    pub const LIGHT: Self = Self {
        dark: false,
        bg_sidebar: 0xFF_EC_EE_F2,
        bg_canvas: 0xFF_F5_F6_F8,
        bg_surface: 0xFF_FF_FF_FF,
        border_surface: 0x0F_0F_17_2A, // rgba(15,23,42,0.06)
        bg_inset: 0xFF_F3_F4_F7,
        bg_control: 0xFF_EC_ED_F1,
        bg_control_selected: 0xFF_FF_FF_FF,
        bg_row_hover: 0x0A_0F_17_2A,  // rgba(15,23,42,0.04)
        bg_row_active: 0x0F_00_88_FF, // rgba(0,136,255,0.06)
        divider: 0x0F_0F_17_2A,       // rgba(15,23,42,0.06)
        switch_off: 0xFF_E3_E4_E8,
        text_primary: 0xFF_14_17_1F,
        text_secondary: 0xFF_63_63_66,
        text_tertiary: 0xFF_8E_8E_93,
        accent: 0xFF_00_88_FF,
        accent_text_on: 0xFF_FF_FF_FF,
        sem_focus: 0xFF_58_56_D6,
        sem_water: 0xFF_32_AD_E6,
        sem_health: 0xFF_34_C7_59,
        sem_warning: 0xFF_FF_8D_28,
        sem_critical: 0xFF_FF_38_3C,
        sem_music: 0xFF_FF_E0_A8,
    };

    /// 暗色主题权威令牌（§2.1）。
    pub const DARK: Self = Self {
        dark: true,
        bg_sidebar: 0xFF_12_13_16,
        bg_canvas: 0xFF_0E_0F_11,
        bg_surface: 0xFF_1A_1B_1F,
        border_surface: 0x0F_FF_FF_FF, // rgba(255,255,255,0.06)
        bg_inset: 0xFF_23_24_29,
        bg_control: 0xFF_2A_2B_31,
        bg_control_selected: 0xFF_3A_3B_42,
        bg_row_hover: 0x0A_FF_FF_FF,  // rgba(255,255,255,0.04)
        bg_row_active: 0x1F_0A_84_FF, // rgba(10,132,255,0.12)
        divider: 0x0F_FF_FF_FF,       // rgba(255,255,255,0.06)
        switch_off: 0xFF_3A_3B_42,
        text_primary: 0xFF_F2_F3_F5,
        text_secondary: 0xFF_A1_A4_AB,
        text_tertiary: 0xFF_6E_71_79,
        accent: 0xFF_0A_84_FF,
        accent_text_on: 0xFF_FF_FF_FF,
        sem_focus: 0xFF_5E_5C_E6,
        sem_water: 0xFF_64_D2_FF,
        sem_health: 0xFF_30_D1_58,
        sem_warning: 0xFF_FF_9F_0A,
        sem_critical: 0xFF_FF_45_3A,
        sem_music: 0xFF_FF_E0_A8,
    };

    /// 语义图标容器底色：按 §2.1 规定在暗色胶囊/暗色模式下用 14%~20% 不透明度。
    pub const fn sem_icon_bg(&self, sem_color: u32) -> u32 {
        argb(sem_color, if self.dark { 0.16 } else { 0.16 })
    }

    /// 语义标签底色（浅色 12%，暗色 18%）。
    pub const fn sem_tag_bg(&self, sem_color: u32) -> u32 {
        argb(sem_color, if self.dark { 0.18 } else { 0.12 })
    }
}

/// 将字号钳位到全局最小值 `MIN_FONT_SIZE`（12 DIP）。
#[inline]
pub const fn clamp_font_size(size: f32) -> f32 {
    if size < MIN_FONT_SIZE {
        MIN_FONT_SIZE
    } else {
        size
    }
}

/// 将字重钳位到 `CJK_MAX_WEIGHT`（600），杜绝中文出现过粗渲染。
#[inline]
pub const fn clamp_ui_weight(weight: u16) -> u16 {
    if weight > CJK_MAX_WEIGHT {
        CJK_MAX_WEIGHT
    } else {
        weight
    }
}
