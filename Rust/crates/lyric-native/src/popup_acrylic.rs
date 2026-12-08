//! A2 / ColorOS 17 独立入岛弹窗深色烟熏水晶外壳（Dark Smoked Crystal）。
//!
//! 严格采用四段中性垂直暗色遮罩（零人工蓝紫底色染色）、统一 `r = 30px` 圆角、
//! 轻悬浮投影与 OLED 兼容 1px 中性细玻璃边。
use crate::layout::Rect;
use dotisle_render::tokens::cos17;
use vello::{
    kurbo::{Affine, BezPath, Stroke},
    peniko::{Color, Fill, Gradient},
    Scene,
};

fn vr(r: Rect) -> vello::kurbo::Rect {
    vello::kurbo::Rect::new(r.x, r.y, r.x + r.w, r.y + r.h)
}

fn argb(value: u32) -> Color {
    Color::from_rgba8(
        (value >> 16) as u8,
        (value >> 8) as u8,
        value as u8,
        (value >> 24) as u8,
    )
}

/// ColorOS 17 展开卡与入岛弹窗统一圆角上限为 `30 DIP`（自动夹紧至半高）。
pub fn shell_radius(radius: f64, height: f64) -> f64 {
    radius.max(0.).min(30.).min(height.max(0.) / 2.)
}

pub fn squircle_path(r: Rect, radius: f64) -> BezPath {
    let rad = if radius.is_finite() {
        radius
            .max(0.)
            .min(r.w.max(0.) / 2.)
            .min(r.h.max(0.) / 2.)
    } else {
        0.
    };
    let mut p = BezPath::new();
    if rad <= 0.5 {
        p.move_to((r.x, r.y));
        p.line_to((r.x + r.w, r.y));
        p.line_to((r.x + r.w, r.y + r.h));
        p.line_to((r.x, r.y + r.h));
        p.close_path();
        return p;
    }
    // Circular quarter-arc cubic approximation.
    let k = 0.552_284_749_830_793_6;
    let (l, t, right, bottom) = (r.x, r.y, r.x + r.w, r.y + r.h);
    p.move_to((l + rad, t));
    p.line_to((right - rad, t));
    p.curve_to(
        (right - rad + rad * k, t),
        (right, t + rad - rad * k),
        (right, t + rad),
    );
    p.line_to((right, bottom - rad));
    p.curve_to(
        (right, bottom - rad + rad * k),
        (right - rad + rad * k, bottom),
        (right - rad, bottom),
    );
    p.line_to((l + rad, bottom));
    p.curve_to(
        (l + rad - rad * k, bottom),
        (l, bottom - rad + rad * k),
        (l, bottom - rad),
    );
    p.line_to((l, t + rad));
    p.curve_to(
        (l, t + rad - rad * k),
        (l + rad - rad * k, t),
        (l + rad, t),
    );
    p.close_path();
    p
}

/// 绘制 ColorOS 17 深色烟熏水晶弹窗壳体：轻悬浮投影 + 四段中性垂直遮罩 + OLED 1px 细边。
pub fn paint_shell(scene: &mut Scene, r: Rect, radius: f64) {
    if r.w <= 1. || r.h <= 1. {
        return;
    }
    let radius = shell_radius(radius, r.h);
    // 轻悬浮环境阴影 + 贴边接触阴影
    scene.draw_blurred_rounded_rect(
        Affine::translate((0., 14.)),
        vr(r),
        argb(0x46000000),
        radius,
        14.0,
    );
    scene.draw_blurred_rounded_rect(
        Affine::translate((0., 4.)),
        vr(r),
        argb(0x2E000000),
        radius,
        5.5,
    );
    let shape = squircle_path(r, radius);
    // 四段垂直中性烟熏水晶渐变（0% 0.96 -> 30% 0.82 -> 60% 0.52 -> 100% 0.42 纯白安全底）
    // 底层先铺纯黑半透衬底保证纯白桌面窗口上文字对比度 >= 7:1，绝不混入蓝紫色。
    let base = Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
        (0.00, argb(cos17::GLASS_STOP_0)),
        (0.30, argb(0xEB_04_04_06)),
        (0.60, argb(0xD6_0C_0C_0E)),
        (1.00, argb(0xBF_10_10_12)),
    ]);
    scene.fill(Fill::NonZero, Affine::IDENTITY, &base, None, &shape);
    let inner = Rect::new(
        r.x + 0.5,
        r.y + 0.5,
        (r.w - 1.).max(1.),
        (r.h - 1.).max(1.),
    );
    scene.stroke(
        &Stroke::new(1.),
        Affine::IDENTITY,
        argb(cos17::OLED_INNER_RIM),
        None,
        &squircle_path(inner, (radius - 0.5).max(0.)),
    );
}

#[cfg(test)]
mod tests {
    use super::*;

    fn path_inside(p: &BezPath, r: Rect) -> bool {
        p.elements().iter().all(|e| match e {
            vello::kurbo::PathEl::MoveTo(p) | vello::kurbo::PathEl::LineTo(p) => {
                p.x >= r.x - 0.001 && p.x <= r.x + r.w + 0.001 && p.y >= r.y - 0.001 && p.y <= r.y + r.h + 0.001
            }
            vello::kurbo::PathEl::QuadTo(_, p) | vello::kurbo::PathEl::CurveTo(_, _, p) => {
                p.x >= r.x - 0.001 && p.x <= r.x + r.w + 0.001 && p.y >= r.y - 0.001 && p.y <= r.y + r.h + 0.001
            }
            vello::kurbo::PathEl::ClosePath => true,
        })
    }

    #[test]
    fn shell_radius_caps_popup_contours_at_thirty_dips() {
        assert_eq!(shell_radius(36., 168.), 30.);
        assert_eq!(shell_radius(30., 92.), 30.);
        assert_eq!(shell_radius(28., 92.), 28.);
        assert_eq!(shell_radius(22., 44.), 22.);
        assert_eq!(shell_radius(30., 40.), 20.);
    }

    #[test]
    fn squircle_stays_inside_the_card_for_every_a2_height() {
        for (w, h) in [(404., 168.), (404., 92.), (250., 42.)] {
            let r = Rect::new(16., 24., w, h);
            let radius = (h / 2.).min(30.);
            assert!(path_inside(&squircle_path(r, radius), r));
            assert!(radius > 0.);
        }
    }
}
