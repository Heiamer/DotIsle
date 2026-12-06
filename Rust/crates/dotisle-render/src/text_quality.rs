//! 字体渲染质量策略（「macOS 风格」文字观感）。
//!
//! 这里集中收集所有与「字形看起来多重」有关的参数，渲染路径（`draw.rs`）只读这里的
//! 结果，不再自己散落魔数。整体由一个开关切换：
//!
//! * [`TextQuality::baseline`]：与历史行为**逐像素一致**（不 embolden、不加 tracking）。
//! * [`TextQuality::macos_style`]：开启 stem darkening 与小字号 tracking。
//!
//! ## 为什么只有这两个能力
//!
//! Vello Hybrid 0.2 是 sparse-strips 光栅器：字形被转成填充路径，解析式覆盖率
//! （u8 alpha）直接乘进颜色后做 premultiplied src-over（见
//! `vello_sparse_shaders-0.2.0/shaders/render.wesl`：`final_color = alpha * payload`）。
//! 它**没有独立覆盖率通道**，因此 macOS 那种「先对覆盖率做 gamma，再混合」的做法
//! 无法照搬：
//!
//! | macOS 特征 | 本实现 | 说明 |
//! |---|---|---|
//! | stem darkening | ✅ 轮廓级膨胀（`glifo::FontEmbolden` → `kurbo::expand_path`） | 与 FreeType `FT_Outline_Embolden` 同一机制 |
//! | gamma 覆盖率混合 | ❌ 不可行 | 无覆盖率通道；见 [`gamma_status`] |
//! | 亚像素水平定位 | ✅ 原本就有 | 字形 x 是 f32 累加 advance，未做取整 |
//! | 光学尺寸 / 小字号 tracking | ✅ parley `LetterSpacing` | 见 [`tracking_em`] |
//!
//! ### gamma 的三种绕法为何都不采用
//!
//! 1. **轮廓级膨胀** —— 这其实就是 stem darkening，它只加粗笔画，不改变覆盖率→
//!    颜色的映射曲线；小字号「灰字」问题里，笔画粗细以外的部分（比如斜线、圆角）
//!    仍然按线性覆盖率混合。而且它和 stem darkening 叠加会让 CJK 糊成一团。
//! 2. **离屏文字层再合成** —— 需要把每一段文字单独渲到一张 R8 覆盖率图、做 CPU/GPU
//!    gamma LUT、再作为图像混回场景。Vello Hybrid 的 `FilterFunction` 里
//!    Brightness/Contrast 还是 TODO（`vello_common-0.2.0/src/filter_effects.rs`），
//!    只能自己做离屏 pass；每帧多一次 texture + 一次全屏合成，且会破坏
//!    `push_clip_layer` 的共享裁剪语义，与「几何不许动」的约束冲突。
//! 3. **改笔刷 alpha 曲线** —— 覆盖率在 shader 里已经和颜色乘完，笔刷只能改颜色本身。
//!    对纯黑字做「提亮 alpha」等于把黑字变灰，方向正好相反；对彩色字则不可逆
//!    （同一 alpha 下不同色相需要不同曲线）。
//!
//! 结论：gamma 特征**不做**，用 stem darkening 覆盖它 80% 的观感收益。这一点在
//! `FONT-RENDERING.md` 里如实标注为「未实现」。

use crate::tokens::MIN_FONT_SIZE;

/// stem darkening 的参考字号（DIP）。12 DIP 是本项目的最小字号，曲线从这里起算。
const REFERENCE_SIZE: f32 = MIN_FONT_SIZE;

/// 12 DIP 处每侧膨胀量（DIP）。来源与推导见 [`stem_darken_px`]。
const DARKEN_AT_REFERENCE: f32 = 0.10;

/// 膨胀量随字号衰减的指数。见 [`stem_darken_px`]。
const DARKEN_FALLOFF: f32 = 0.72;

/// 小于该膨胀量（DIP）直接视为 0，避免给大字生成无意义的缓存条目。
const DARKEN_EPSILON: f32 = 0.004;

/// 膨胀量的量化步长（DIP），1/64 像素。
///
/// glifo 的 `OutlineKey` 里带着 embolden 的 f32 位模式
/// （`glifo-0.3.0/src/glyph.rs:1765`），而未 hint 的轮廓是以 `upem` 尺寸缓存的
/// （`GlyphScaleProperties::new` 的 else 分支），所以**同一字形在改动前所有字号
/// 共用一份轮廓**；加上膨胀量后，每个字号都算出一个不同的量，轮廓就按字号
/// 复制。量化到 1/64 DIP 后，12–48 DIP 这 37 个整数字号只落成 5 档
/// （0.0938 / 0.0781 / 0.0625 / 0.0469 / 0.0312），代价是膨胀量最多偏
/// 0.0078 DIP——相对于 0.1 DIP 的总量是 7.8%，肉眼不可分辨。
const DARKEN_QUANTUM: f32 = 1.0 / 64.0;

/// 小字号 tracking 的参考字号（DIP）。
const TRACKING_REFERENCE: f32 = 14.0;

/// 参考字号处的 tracking（em）。
const TRACKING_AT_REFERENCE: f32 = 0.008;

/// 小字号放宽的上限（em），防止极小的自定义字号把字距拉爆。
const TRACKING_CEILING: f32 = 0.012;

/// 大字号收紧的下限（em）。负值 = 收紧。
const TRACKING_FLOOR: f32 = -0.006;

/// 文字质量策略。`Copy`，可以按调用点传递，不需要全局可变状态。
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct TextQuality {
    /// 是否启用合成 stem darkening。
    pub stem_darkening: bool,
    /// 是否启用小字号 tracking。
    pub optical_tracking: bool,
}

impl TextQuality {
    /// 历史行为：不膨胀、不加字距。与旧版本逐像素一致。
    pub const fn baseline() -> Self {
        Self {
            stem_darkening: false,
            optical_tracking: false,
        }
    }

    /// macOS 风格：开启 stem darkening 与小字号 tracking。
    pub const fn macos_style() -> Self {
        Self {
            stem_darkening: true,
            optical_tracking: true,
        }
    }

    /// 当前生效的策略。默认走 macOS 风格；设置项或测试可通过
    /// [`set_active`] 切回 baseline 做 A/B。
    pub fn active() -> Self {
        ACTIVE.with(|v| v.get()).unwrap_or_else(default_quality)
    }

    /// 每侧膨胀量（DIP），随字号单调递减。
    ///
    /// 曲线依据：FreeType 的 autohinter `darkening-parameters` 默认表（单位
    /// 1/1000 px）在 stem 宽度 0.5px 处给 0.4px、1px 处给 0.275px、1.667px 处给
    /// 0.275px、≥2.333px 处给 0——也就是「小字多补、大字不补」，且补偿量本身
    /// 小于半个像素。本实现以最小字号 12 DIP 为锚点取 0.10 DIP（约为 FreeType
    /// 12px 处 0.275px 的 1/3，因为我们同时不做 hinting，hinting 本身已经会
    /// 把竖笔吸附到整像素从而增加视觉重量），再按 `(size/12)^-0.72` 衰减：
    ///
    /// | 字号 | 连续值 | 量化后（1/64） | 笔画总增宽 |
    /// |---|---|---|---|
    /// | 12 | 0.1000 | 0.0938 | 0.188 |
    /// | 13 | 0.0942 | 0.0938 | 0.188 |
    /// | 14 | 0.0893 | 0.0938 | 0.188 |
    /// | 16 | 0.0815 | 0.0781 | 0.156 |
    /// | 20 | 0.0695 | 0.0625 | 0.125 |
    /// | 32 | 0.0499 | 0.0469 | 0.094 |
    ///
    /// 0.72 这个指数让 12→20 DIP 的补偿只下降 30%，而不是线性下降 40%：
    /// 小字号区间是主要观感区间，需要保持接近恒定；同时 32 DIP 处仍保留
    /// 0.05 DIP，对应 FreeType 表里 1.667px stem 仍补 0.275px 的行为。
    /// 返回值已按 [`DARKEN_QUANTUM`] 量化，表里「量化后」是实际生效的量。
    pub fn stem_darken_px(&self, size: f32) -> f32 {
        if !self.stem_darkening || size <= 0. {
            return 0.;
        }
        let size = size.max(MIN_FONT_SIZE);
        let amount = DARKEN_AT_REFERENCE * (size / REFERENCE_SIZE).powf(-DARKEN_FALLOFF);
        if amount < DARKEN_EPSILON {
            return 0.;
        }
        // 量化见 [`DARKEN_QUANTUM`]：相邻字号共用同一份轮廓缓存。
        (amount / DARKEN_QUANTUM).round() * DARKEN_QUANTUM
    }

    /// 每侧膨胀量换算到字体单位（`upem` 空间）。
    ///
    /// glifo 对**未 hint** 的字形以 `upem` 尺寸缓存轮廓，再用 `font_size/upem`
    /// 缩放绘制（`GlyphScaleProperties::new` 的 else 分支）。因此
    /// `kurbo::expand_path` 收到的量必须是 `upem` 空间的量，否则实际笔画增宽
    /// 会被 `font_size/upem` 再乘一次。
    pub fn embolden_font_units(&self, size: f32, upem: f32) -> f32 {
        if upem <= 0. {
            return 0.;
        }
        self.stem_darken_px(size) * upem / size
    }

    /// 小字号 tracking（em）。小字加宽、大字收紧，约 24 DIP 处过零。
    ///
    /// 依据：Apple HIG 对 SF Pro 的做法是 Text（≤19pt）加正字距、Display
    /// （≥20pt）收紧；本实现取同一方向但幅度保守，因为 DotIsle 的宽度预算
    /// 参与省略号拟合与裁剪矩形，字距变化会同时改变布局，必须在 `layout_key`
    /// 里一并生效。实际取值：
    ///
    /// | 字号 (DIP) | tracking (em) | 每字 (DIP) |
    /// |---|---|---|
    /// | 12 | +0.0099 | +0.118 |
    /// | 14 | +0.0080 | +0.112 |
    /// | 16 | +0.0064 | +0.102 |
    /// | 20 | +0.0037 | +0.074 |
    /// | 24 | +0.0015 | +0.037 |
    /// | 32 | −0.0019 | −0.061 |
    /// | ≥48 | −0.0060（下限） | — |
    pub fn tracking_em(&self, size: f32) -> f32 {
        if !self.optical_tracking || size <= 0. {
            return 0.;
        }
        let ratio = (size / TRACKING_REFERENCE).ln();
        (TRACKING_AT_REFERENCE - ratio * 0.012).clamp(TRACKING_FLOOR, TRACKING_CEILING)
    }

    /// tracking 的像素值（DIP）。
    pub fn tracking_px(&self, size: f32) -> f32 {
        self.tracking_em(size) * size
    }
}

thread_local! {
    static ACTIVE: std::cell::Cell<Option<TextQuality>> = const { std::cell::Cell::new(None) };
}

/// 进程级默认策略。`DOTISLE_TEXT_QUALITY=baseline` 可切回旧行为，用于 A/B 截图
/// 与线上回滚，不需要重新编译。取值：`baseline` / `macos`（默认）。
fn default_quality() -> TextQuality {
    static DEFAULT: std::sync::OnceLock<TextQuality> = std::sync::OnceLock::new();
    *DEFAULT.get_or_init(|| match std::env::var("DOTISLE_TEXT_QUALITY").as_deref() {
        Ok("baseline") => TextQuality::baseline(),
        _ => TextQuality::macos_style(),
    })
}

/// 切换当前线程生效的策略。
pub fn set_active(quality: TextQuality) {
    ACTIVE.with(|v| v.set(Some(quality)));
}

/// gamma 特征的实现状态，供报告与测试断言使用。
///
/// 返回 `None` 表示未实现；原因写在模块文档里。这个函数存在的意义是让
/// 「未实现」成为一个可查询的事实，而不是文档里的一句口头声明。
pub fn gamma_status() -> Option<&'static str> {
    None
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn baseline_is_a_no_op() {
        let q = TextQuality::baseline();
        for size in [12., 13., 14., 16., 20., 32.] {
            assert_eq!(q.stem_darken_px(size), 0.);
            assert_eq!(q.embolden_font_units(size, 1000.), 0.);
            assert_eq!(q.tracking_em(size), 0.);
            assert_eq!(q.tracking_px(size), 0.);
        }
    }

    #[test]
    fn darkening_is_monotonic_and_bounded() {
        let q = TextQuality::macos_style();
        let sizes = [12., 13., 14., 16., 20., 32., 64.];
        let mut last = f32::INFINITY;
        for size in sizes {
            let px = q.stem_darken_px(size);
            assert!(px > 0., "size {size} should darken");
            assert!(px <= last, "size {size} must not exceed smaller sizes");
            assert!(px < 0.25, "size {size} must stay below a quarter pixel");
            last = px;
        }
        // 笔画总增宽不超过 0.2 DIP，中文小字不会被糊死。
        assert!(q.stem_darken_px(12.) * 2. <= 0.2);
    }

    #[test]
    fn quantization_stays_within_one_step() {
        let q = TextQuality::macos_style();
        for size in [12., 13., 14., 16., 20., 24., 32., 48.] {
            let raw = DARKEN_AT_REFERENCE * (size / REFERENCE_SIZE).powf(-DARKEN_FALLOFF);
            let quantized = q.stem_darken_px(size);
            assert!(
                (quantized - raw).abs() <= DARKEN_QUANTUM * 0.5 + 1e-6,
                "size {size}: {raw} -> {quantized} exceeds half a quantum"
            );
            // 量化后的值必须仍是 1/64 的整数倍，否则缓存共享失效。
            let steps = quantized / DARKEN_QUANTUM;
            assert!((steps - steps.round()).abs() < 1e-3, "size {size} not quantized");
        }
        // 12/13/14 DIP 应当落在同一档，这正是减少轮廓条目的关键。
        assert_eq!(q.stem_darken_px(12.), q.stem_darken_px(13.));
        assert_eq!(q.stem_darken_px(13.), q.stem_darken_px(14.));
    }

    #[test]
    fn font_units_cancel_the_draw_scale() {
        let q = TextQuality::macos_style();
        for (size, upem) in [(12., 2048.), (16., 1000.), (32., 2048.)] {
            let units = q.embolden_font_units(size, upem);
            // 反算回设备空间：expand 在 upem 空间发生，绘制时乘 size/upem。
            let device = units * size / upem;
            assert!((device - q.stem_darken_px(size)).abs() < 1e-4);
        }
    }

    #[test]
    fn tracking_shrinks_as_size_grows() {
        let q = TextQuality::macos_style();
        assert!(q.tracking_em(12.) > q.tracking_em(14.));
        assert!(q.tracking_em(14.) > q.tracking_em(32.));
        assert!(q.tracking_em(12.) > 0.);
        assert!(q.tracking_em(64.) < 0.);
        assert!(q.tracking_em(64.) >= TRACKING_FLOOR);
    }

    #[test]
    fn gamma_is_honestly_reported_as_missing() {
        assert!(gamma_status().is_none());
    }
}
