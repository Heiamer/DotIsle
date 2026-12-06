//! A2 independent-popup Acrylic shell.
//!
//! This is deliberately separate from the expanded music card material: the
//! handoff's A2 cards use their own rounded contour, opaque obsidian base,
//! restrained inner rim and short contact shadow. It also keeps the A2 paint
//! seam narrow so the shared A1 Acrylic rework can replace the body without
//! touching popup layout.
use crate::layout::Rect;
use vello::{
    kurbo::{Affine, BezPath, Stroke},
    peniko::{Color, Fill},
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

/// A2 cards use a restrained 24 DIP rounded contour. The reference board's
/// painted shell edge measures circular at this radius (the former G2 control
/// points produced a visibly tighter corner at the same nominal radius).
pub fn shell_radius(radius: f64, height: f64) -> f64 {
    // Tall A2 cards are the 24 DIP reference contour; short device/OSD cards
    // keep their rounder pill family.
    let cap = if height >= 100. { 24. } else { 28. };
    radius.max(0.).min(cap).min(height.max(0.) / 2.)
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

/// Paint A2's opaque black shell, soft shadow and inside hairline rim.
pub fn paint_shell(scene: &mut Scene, r: Rect, radius: f64) {
    if r.w <= 1. || r.h <= 1. {
        return;
    }
    let radius = shell_radius(radius, r.h);
    // Figma 08 A2 has contact and ambient shadows at 6 and 20 DIP.
    scene.draw_blurred_rounded_rect(
        Affine::translate((0., 20.)),
        vr(r),
        argb(0x42000000),
        radius,
        18.9,
    );
    scene.draw_blurred_rounded_rect(
        Affine::translate((0., 6.)),
        vr(r),
        argb(0x38000000),
        radius,
        6.9,
    );
    let shape = squircle_path(r, radius);
    scene.fill(Fill::NonZero, Affine::IDENTITY, argb(0xff000000), None, &shape);
    let inner = Rect::new(
        r.x + 0.5,
        r.y + 0.5,
        (r.w - 1.).max(1.),
        (r.h - 1.).max(1.),
    );
    scene.stroke(
        &Stroke::new(1.),
        Affine::IDENTITY,
        argb(0x1affffff),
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
    fn shell_radius_caps_tall_popup_contours_at_twenty_four_dips() {
        assert_eq!(shell_radius(30., 162.), 24.);
        assert_eq!(shell_radius(28., 162.), 24.);
        assert_eq!(shell_radius(28., 66.), 28.);
        assert_eq!(shell_radius(22., 44.), 22.);
        assert_eq!(shell_radius(30., 40.), 20.);
    }

    #[test]
    fn squircle_stays_inside_the_card_for_every_a2_height() {
        for (w, h) in [(440., 162.), (440., 106.), (440., 104.), (440., 96.), (440., 70.), (440., 66.), (240., 44.)] {
            let r = Rect::new(16., 24., w, h);
            let radius = (h / 2.).min(28.);
            assert!(path_inside(&squircle_path(r, radius), r));
            assert!(radius > 0.);
        }
    }
}
